// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "screen_fit.h"

#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cmath>
#include <stdexcept>
#include <string>
#include <cstdio>
#include <cstring>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "d3d.h"
#include "feature_log.h"
#include "window_style.h"

// Carried over from la-noire-headtracking (src/screen_fit.cpp), which showed a
// 16:9 game between blurred sides on a 32:9 monitor and followed the monitor
// between 16:9 and 32:9 while the game ran.
namespace uht::bondi::screen_fit {
namespace {

namespace log = ::cameraunlock::logging;

// IDXGISwapChain vtable slots.
constexpr int kSetFullscreenState = 10;
constexpr int kGetBuffer = 9;
constexpr int kGetDesc = 12;
constexpr int kResizeBuffers = 13;
constexpr int kResizeTarget = 14;

// The monitor is read again every kMonitorCheckFrames presents, so a switch
// between 16:9 and 32:9 while the game runs is followed.
constexpr int kMonitorCheckFrames = 30;

// The background: the frame's mip at 1/16 of its size, blurred twice each way
// and drawn at this brightness.
constexpr UINT kBlurMip = 4;
constexpr int kBlurPasses = 2;
constexpr float kBackgroundBrightness = 0.35f;

// Letterbox bars the game draws itself (cutscenes) are cropped, so the scene
// fills the monitor's height and shows wider. They are measured on the frame's
// mip 2 every kBarSampleFrames frames, read back kBarStaging samples later so
// the GPU is never waited on. A row is bar when every pixel's brightest
// channel is at most kBarLevel of 255; bars count when both are at least
// kMinBar and at most kMaxBar of the height, and match within an eighth.
// Less bar at the bottom than that (subtitles) stops the crop
// until the bars go away. The crop eases with a kCropEaseSeconds time constant.
constexpr UINT kBarMip = 2;
constexpr int kBarSampleFrames = 6;
constexpr int kBarStaging = 3;
constexpr int kBarLevel = 3;
constexpr float kMinBar = 0.03f;
constexpr float kMaxBar = 0.15f;  // a 2.39:1 film in 16:9 is 0.13
constexpr double kCropEaseSeconds = 0.12;

using GetBuffer_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, REFIID, void**);
using GetDesc_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC*);
using ResizeBuffers_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, const DXGI_MODE_DESC*);
using SetFullscreenState_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, BOOL, IDXGIOutput*);
using MoveWindow_t = BOOL(WINAPI*)(HWND, int, int, int, int, BOOL);
using GetCursorPos_t = BOOL(WINAPI*)(LPPOINT);

GetBuffer_t g_getBuffer = nullptr;
GetDesc_t g_getDesc = nullptr;
ResizeBuffers_t g_resizeBuffers = nullptr;
ResizeTarget_t g_resizeTarget = nullptr;
SetFullscreenState_t g_setFullscreenState = nullptr;
MoveWindow_t g_moveWindow = nullptr;
GetCursorPos_t g_getCursorPos = nullptr;

const char kShaders[] = R"(
cbuffer Constants : register(b0) { float4 uvTransform; float4 params; };
Texture2D Source : register(t0);
SamplerState Linear : register(s0);
void Fullscreen(uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD0) {
    uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 Copy(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    return float4(Source.SampleLevel(Linear, uv * uvTransform.xy + uvTransform.zw, params.w).rgb * params.x, 1);
}
float4 Blur(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    const float w[5] = {0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216};
    float3 c = Source.SampleLevel(Linear, uv, 0).rgb * w[0];
    [unroll] for (int i = 1; i < 5; ++i) {
        c += Source.SampleLevel(Linear, uv + params.yz * i, 0).rgb * w[i];
        c += Source.SampleLevel(Linear, uv - params.yz * i, 0).rgb * w[i];
    }
    return float4(c, 1);
}
)";

struct PassConstants {
    float uvTransform[4];
    float params[4];  // brightness, blur step u, blur step v, mip
};

// Everything below belongs to the one swap chain the game presents with.
struct Fit {
    IDXGISwapChain* swapChain = nullptr;
    // A swap chain of the fit's own on the game's window, the monitor's size,
    // for a game whose swap chain was made before the hooks: the game draws
    // into its own buffer as it always has, the frame is copied out of it at
    // Present and shown through this one, and the game's is never presented.
    // Null when the game draws into the fit's texture.
    IDXGISwapChain* own = nullptr;
    HWND window = nullptr;
    bool active = false;
    UINT gameWidth = 0, gameHeight = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    UINT flags = 0;
    RECT monitor = {};  // written and read under g_monitorLock
    HMONITOR monitorHandle = nullptr;
    unsigned presents = 0;

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext1* context = nullptr;
    ID3DDeviceContextState* state = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* copy = nullptr;
    ID3D11PixelShader* blur = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11Buffer* constants = nullptr;

    ID3D11Texture2D* frame = nullptr;  // what the game draws into
    ID3D11ShaderResourceView* frameView = nullptr;
    ID3D11Texture2D* mips = nullptr;
    ID3D11ShaderResourceView* mipsView = nullptr;
    ID3D11Texture2D* blurTex[2] = {};
    ID3D11RenderTargetView* blurTarget[2] = {};
    ID3D11ShaderResourceView* blurView[2] = {};
    UINT blurWidth = 0, blurHeight = 0;
    ID3D11RenderTargetView* backBuffer = nullptr;

    ID3D11Texture2D* barStaging[kBarStaging] = {};
    bool barPending[kBarStaging] = {};
    UINT barWidth = 0, barHeight = 0;
    int frameCount = 0;
    int barSlot = 0;
    int lastBar = -1;      // rows of mip kBarMip, from the last sample
    float cropTarget = 0;  // fraction of the height cut from top and bottom
    float crop = 0;
    bool subtitled = false;
    LARGE_INTEGER lastPresent = {};
};
Fit g_fit;
// The last swap chain of the game's window the fit was decided for, taken or
// not. A new one (the game may make one when its resolution changes) is
// decided again; swap chains of other windows (overlays) are left alone.
IDXGISwapChain* g_decidedFor = nullptr;
// The game's window when it runs in one and was left so. While it is there no
// other window's swap chain is taken for the game's.
HWND g_leftWindow = nullptr;
// The window hooks read the monitor on the game's window thread while the
// render thread follows a change of it.
std::mutex g_monitorLock;

// The hooks are in; until then Present leaves every swap chain alone.
bool g_started = false;

// Read by the window and input hooks on other threads.
std::atomic<HWND> g_fitWindow{nullptr};
std::atomic<LONG> g_picture[4];  // left, top, width, height in client pixels
std::atomic<LONG> g_client[2];   // width, height
std::atomic<float> g_cropShown{0};

template <typename T>
void SafeRelease(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

bool MonitorRect(HMONITOR monitor, RECT& out) {
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) {
        log::Line("fit: could not read the game window's monitor (error %lu)", GetLastError());
        return false;
    }
    out = info.rcMonitor;
    return true;
}

RECT Monitor() {
    std::lock_guard<std::mutex> lock(g_monitorLock);
    return g_fit.monitor;
}

void SetMonitor(const RECT& m) {
    std::lock_guard<std::mutex> lock(g_monitorLock);
    g_fit.monitor = m;
}

// `async` for a call from the render thread, which must not wait on the
// window's own thread.
void CoverMonitor(HWND window, const RECT& m, bool async = false) {
    SetWindowLongW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowLongW(window, GWL_EXSTYLE, GetWindowLongW(window, GWL_EXSTYLE) & ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE));
    if (async)
        SetWindowPos(window, nullptr, m.left, m.top, m.right - m.left, m.bottom - m.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_ASYNCWINDOWPOS);
    else
        g_moveWindow(window, m.left, m.top, m.right - m.left, m.bottom - m.top, TRUE);
}

// The most of the frame's height cut from top and bottom whose rest still
// fits the monitor's width: none where the monitor is no wider than the game.
float MaxCrop() {
    const RECT m = Monitor();
    const float monitorShape = float(m.right - m.left) / float(m.bottom - m.top);
    const float gameShape = float(g_fit.gameWidth) / float(g_fit.gameHeight);
    return monitorShape > gameShape ? (1 - gameShape / monitorShape) / 2 : 0;
}

// Places the picture for a crop of `crop` of the frame's height at top and
// bottom: the rest scaled to fit the monitor, centred.
void Layout(float crop) {
    const RECT m = Monitor();
    const float mw = float(m.right - m.left);
    const float mh = float(m.bottom - m.top);
    const float contentHeight = g_fit.gameHeight * (1 - 2 * crop);
    const float s = (std::min)(mw / g_fit.gameWidth, mh / contentHeight);
    const LONG w = LONG(std::lround(g_fit.gameWidth * s)), h = LONG(std::lround(contentHeight * s));
    g_picture[0] = (LONG(mw) - w) / 2;
    g_picture[1] = (LONG(mh) - h) / 2;
    g_picture[2] = w;
    g_picture[3] = h;
    g_client[0] = LONG(mw);
    g_client[1] = LONG(mh);
    g_cropShown = crop;
}

ID3DBlob* Compile(HMODULE compiler, const char* entry, const char* target) {
    auto compile = reinterpret_cast<pD3DCompile>(GetProcAddress(compiler, "D3DCompile"));
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kShaders, sizeof(kShaders) - 1, "screen_fit", nullptr, nullptr, entry, target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr)) {
        log::Line("fit: shader %s did not compile (0x%08lx): %s", entry, hr,
             errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
        SafeRelease(errors);
        return nullptr;
    }
    SafeRelease(errors);
    return code;
}

bool CreatePipeline() {
    HRESULT hr = g_fit.swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_fit.device));
    if (FAILED(hr)) {
        log::Line("fit: the swap chain has no D3D11 device (0x%08lx)", hr);
        return false;
    }
    ID3D11DeviceContext* immediate = nullptr;
    g_fit.device->GetImmediateContext(&immediate);
    hr = immediate->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_fit.context));
    immediate->Release();
    if (FAILED(hr)) {
        log::Line("fit: no ID3D11DeviceContext1 (0x%08lx)", hr);
        return false;
    }
    ID3D11Device1* device1 = nullptr;
    hr = g_fit.device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&device1));
    if (FAILED(hr)) {
        log::Line("fit: no ID3D11Device1 (0x%08lx)", hr);
        return false;
    }
    const D3D_FEATURE_LEVEL level = g_fit.device->GetFeatureLevel();
    const UINT stateFlags = (g_fit.device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                                ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    hr = device1->CreateDeviceContextState(stateFlags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                           &g_fit.state);
    device1->Release();
    if (FAILED(hr)) {
        log::Line("fit: could not create a device context state (0x%08lx)", hr);
        return false;
    }

    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!compiler) {
        log::Line("fit: d3dcompiler_47.dll not found (error %lu)", GetLastError());
        return false;
    }
    ID3DBlob* vs = Compile(compiler, "Fullscreen", "vs_4_0");
    ID3DBlob* copy = Compile(compiler, "Copy", "ps_4_0");
    ID3DBlob* blur = Compile(compiler, "Blur", "ps_4_0");
    bool ok = vs && copy && blur;
    ok = ok && SUCCEEDED(g_fit.device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_fit.vs));
    ok = ok && SUCCEEDED(g_fit.device->CreatePixelShader(copy->GetBufferPointer(), copy->GetBufferSize(), nullptr, &g_fit.copy));
    ok = ok && SUCCEEDED(g_fit.device->CreatePixelShader(blur->GetBufferPointer(), blur->GetBufferSize(), nullptr, &g_fit.blur));
    SafeRelease(vs);
    SafeRelease(copy);
    SafeRelease(blur);
    if (!ok) {
        log::Line("fit: could not create the shaders");
        return false;
    }

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(PassConstants);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(g_fit.device->CreateSamplerState(&sd, &g_fit.sampler)) ||
        FAILED(g_fit.device->CreateBuffer(&bd, nullptr, &g_fit.constants))) {
        log::Line("fit: could not create the sampler or constant buffer");
        return false;
    }
    return true;
}

void ReleaseTargets() {
    SafeRelease(g_fit.frameView);
    SafeRelease(g_fit.frame);
    SafeRelease(g_fit.mipsView);
    SafeRelease(g_fit.mips);
    for (int i = 0; i < 2; ++i) {
        SafeRelease(g_fit.blurView[i]);
        SafeRelease(g_fit.blurTarget[i]);
        SafeRelease(g_fit.blurTex[i]);
    }
    SafeRelease(g_fit.backBuffer);
    for (int i = 0; i < kBarStaging; ++i) {
        SafeRelease(g_fit.barStaging[i]);
        g_fit.barPending[i] = false;
    }
}

bool CreateTargets() {
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = g_fit.gameWidth;
    td.Height = g_fit.gameHeight;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = g_fit.format;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_fit.device->CreateTexture2D(&td, nullptr, &g_fit.frame)) ||
        FAILED(g_fit.device->CreateShaderResourceView(g_fit.frame, nullptr, &g_fit.frameView))) {
        log::Line("fit: could not create the %ux%u frame texture", td.Width, td.Height);
        return false;
    }
    td.MipLevels = kBlurMip + 1;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (FAILED(g_fit.device->CreateTexture2D(&td, nullptr, &g_fit.mips)) ||
        FAILED(g_fit.device->CreateShaderResourceView(g_fit.mips, nullptr, &g_fit.mipsView))) {
        log::Line("fit: could not create the mipped frame copy");
        return false;
    }
    g_fit.blurWidth = (std::max)(1u, g_fit.gameWidth >> kBlurMip);
    g_fit.blurHeight = (std::max)(1u, g_fit.gameHeight >> kBlurMip);
    td.Width = g_fit.blurWidth;
    td.Height = g_fit.blurHeight;
    td.MipLevels = 1;
    td.MiscFlags = 0;
    for (int i = 0; i < 2; ++i) {
        if (FAILED(g_fit.device->CreateTexture2D(&td, nullptr, &g_fit.blurTex[i])) ||
            FAILED(g_fit.device->CreateRenderTargetView(g_fit.blurTex[i], nullptr, &g_fit.blurTarget[i])) ||
            FAILED(g_fit.device->CreateShaderResourceView(g_fit.blurTex[i], nullptr, &g_fit.blurView[i]))) {
            log::Line("fit: could not create the blur targets");
            return false;
        }
    }
    g_fit.barWidth = (std::max)(1u, g_fit.gameWidth >> kBarMip);
    g_fit.barHeight = (std::max)(1u, g_fit.gameHeight >> kBarMip);
    td.Width = g_fit.barWidth;
    td.Height = g_fit.barHeight;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (int i = 0; i < kBarStaging; ++i) {
        if (FAILED(g_fit.device->CreateTexture2D(&td, nullptr, &g_fit.barStaging[i]))) {
            log::Line("fit: could not create the letterbox readback");
            return false;
        }
    }
    return true;
}

// The swap chain the picture is shown through.
IDXGISwapChain* Output() { return g_fit.own ? g_fit.own : g_fit.swapChain; }

// Sizes the shown swap chain's buffer to the monitor and makes the view the
// picture is drawn into.
bool SizeToMonitor(UINT count) {
    SafeRelease(g_fit.backBuffer);
    const RECT m = Monitor();
    HRESULT hr = g_resizeBuffers(Output(), count, m.right - m.left, m.bottom - m.top, g_fit.format,
                                 g_fit.own ? 0 : g_fit.flags);
    if (FAILED(hr)) {
        log::Line("fit: could not size the swap chain to the monitor (0x%08lx)", hr);
        return false;
    }
    ID3D11Texture2D* buffer = nullptr;
    hr = g_getBuffer(Output(), 0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buffer));
    if (FAILED(hr)) {
        log::Line("fit: could not get the swap chain's buffer (0x%08lx)", hr);
        return false;
    }
    hr = g_fit.device->CreateRenderTargetView(buffer, nullptr, &g_fit.backBuffer);
    buffer->Release();
    if (FAILED(hr)) {
        log::Line("fit: could not create a view of the swap chain's buffer (0x%08lx)", hr);
        return false;
    }
    return true;
}

void LogLayout() {
    log::Line("fit: the game renders %ux%u, shown at %ldx%ld in the middle of a %ldx%ld monitor", g_fit.gameWidth,
         g_fit.gameHeight, g_picture[2].load(), g_picture[3].load(), g_client[0].load(), g_client[1].load());
}

// Makes the game's targets at its resolution and sizes the swap chain to the
// monitor.
bool Resize(UINT count) {
    ReleaseTargets();
    if (!CreateTargets() || !SizeToMonitor(count)) return false;
    g_fit.crop = g_fit.cropTarget = 0;
    g_fit.lastBar = -1;
    g_fit.subtitled = false;
    Layout(0);
    LogLayout();
    return true;
}

void ReleasePipeline() {
    ReleaseTargets();
    SafeRelease(g_fit.constants);
    SafeRelease(g_fit.sampler);
    SafeRelease(g_fit.blur);
    SafeRelease(g_fit.copy);
    SafeRelease(g_fit.vs);
    SafeRelease(g_fit.state);
    SafeRelease(g_fit.context);
    SafeRelease(g_fit.device);
}

void TearDown() {
    g_fit.active = false;
    g_fitWindow = nullptr;
    ReleasePipeline();
    SafeRelease(g_fit.own);
    SafeRelease(g_fit.swapChain);
}

// A swap chain the fit has not decided for yet, of the game's window (or of
// any window while nothing is fitted). False for the fitted one and for other
// windows' swap chains.
bool IsNewGameSwapChain(IDXGISwapChain* sc, DXGI_SWAP_CHAIN_DESC& desc) {
    if (sc == g_fit.swapChain || sc == g_fit.own || sc == g_decidedFor) return false;
    const HRESULT hr = g_getDesc(sc, &desc);
    if (FAILED(hr)) {
        log::Line("fit: could not read a swap chain (0x%08lx); it is left as the game draws it", hr);
        g_decidedFor = sc;
        return false;
    }
    if (g_fit.swapChain && desc.OutputWindow != g_fit.window) return false;
    if (IsWindow(g_leftWindow) && desc.OutputWindow != g_leftWindow) return false;
    g_decidedFor = sc;
    return true;
}

// Takes the game's swap chain `sc` for the fit, with its window's monitor in `m`.
bool Take(IDXGISwapChain* sc, const DXGI_SWAP_CHAIN_DESC& desc, RECT& m) {
    const HMONITOR handle = MonitorFromWindow(desc.OutputWindow, MONITOR_DEFAULTTONEAREST);
    if (!MonitorRect(handle, m)) return false;
    g_fit.swapChain = sc;
    g_fit.window = desc.OutputWindow;
    g_fit.gameWidth = desc.BufferDesc.Width;
    g_fit.gameHeight = desc.BufferDesc.Height;
    g_fit.format = desc.BufferDesc.Format;
    g_fit.flags = desc.Flags;
    g_fit.monitorHandle = handle;
    SetMonitor(m);
    return true;
}

// The fit covers the monitor, so a game set to run in a window is not fitted.
bool LeftInItsWindow(const DXGI_SWAP_CHAIN_DESC& desc) {
    if (!RunsInAWindow(GetWindowLongW(desc.OutputWindow, GWL_STYLE))) return false;
    g_leftWindow = desc.OutputWindow;
    ::uht::feature::Off("screen-fit", "the game is set to run in a window, so its window and picture are left as the game has them");
    return true;
}

void Activate(IDXGISwapChain* sc, const RECT& m, bool async) {
    // Held so a later swap chain made at the same address is not taken for this one.
    sc->AddRef();
    g_fit.active = true;
    ::uht::feature::On("screen-fit");
    g_fitWindow = g_fit.window;
    CoverMonitor(g_fit.window, m, async);
}

// First sight of a swap chain of the game's: the game draws into a texture of
// its own resolution, and the swap chain's buffer, the size of the monitor,
// shows it whole and centred, with a blurred copy beside it where the shapes
// differ. Done whatever the monitor's shape is, so the picture follows the
// monitor when it changes while the game runs.
void Decide(IDXGISwapChain* sc) {
    DXGI_SWAP_CHAIN_DESC desc;
    if (!IsNewGameSwapChain(sc, desc)) return;
    if (g_fit.swapChain) {
        log::Line("fit: the game made a new swap chain");
        TearDown();
    }
    if (LeftInItsWindow(desc)) return;
    RECT m;
    if (!Take(sc, desc, m)) return;
    if (!CreatePipeline() || !Resize(0)) {
        ::uht::feature::Off("screen-fit", "the fit's own textures or the monitor-sized buffer could not be made; the picture is left as the game draws it");
        ReleasePipeline();
        g_resizeBuffers(sc, 0, desc.BufferDesc.Width, desc.BufferDesc.Height, desc.BufferDesc.Format, desc.Flags);
        g_fit.swapChain = nullptr;
        return;
    }
    Activate(sc, m, false);
}

std::string Hex(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08lx", static_cast<unsigned long>(hr));
    return text;
}

// A swap chain of the game's first seen at Present was made before the hooks,
// and the game holds its buffer, so it cannot be handed the fit's texture or
// sized to the monitor. The fit makes a swap chain of its own on the game's
// window instead, the monitor's size, and shows each frame through it.
void DecideLate(IDXGISwapChain* sc, const DXGI_SWAP_CHAIN_DESC& desc) {
    DWORD pid = 0;
    GetWindowThreadProcessId(desc.OutputWindow, &pid);
    // Another window's swap chain (an overlay's, a splash screen's) is left alone.
    if (pid != GetCurrentProcessId() || GetWindow(desc.OutputWindow, GW_OWNER) || GetParent(desc.OutputWindow)) return;
    if (LeftInItsWindow(desc)) return;
    bool leftFullscreen = false;
    const auto off = [&](const std::string& why) {
        ::uht::feature::Off("screen-fit", "HeadStart came in after the game had made its swap chain, and " + why +
                                              "; the picture is left as the game draws it");
        ReleasePipeline();
        SafeRelease(g_fit.own);
        g_fit.swapChain = nullptr;
        if (leftFullscreen) g_setFullscreenState(sc, TRUE, nullptr);
    };
    if (desc.SampleDesc.Count != 1) {
        off("the game's buffer is multisampled (" + std::to_string(desc.SampleDesc.Count) + " samples), which the fit does not copy");
        return;
    }
    // Out of exclusive full screen first, so the monitor is read at the desktop's size.
    BOOL fullscreen = FALSE;
    if (SUCCEEDED(sc->GetFullscreenState(&fullscreen, nullptr)) && fullscreen) {
        const HRESULT hr = g_setFullscreenState(sc, FALSE, nullptr);
        if (FAILED(hr)) {
            off("its full screen could not be left (" + Hex(hr) + ")");
            return;
        }
        leftFullscreen = true;
    }
    RECT m;
    if (!Take(sc, desc, m)) {
        off("its window's monitor could not be read");
        return;
    }
    if (!CreatePipeline()) {
        off("the fit's shaders or state could not be made");
        return;
    }
    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory* factory = nullptr;
    HRESULT hr = g_fit.device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice));
    if (SUCCEEDED(hr)) hr = dxgiDevice->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory));
    if (SUCCEEDED(hr)) {
        DXGI_SWAP_CHAIN_DESC own = {};
        own.BufferDesc.Width = UINT(m.right - m.left);
        own.BufferDesc.Height = UINT(m.bottom - m.top);
        own.BufferDesc.Format = desc.BufferDesc.Format;
        own.SampleDesc.Count = 1;
        own.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        own.BufferCount = 1;
        own.OutputWindow = desc.OutputWindow;
        own.Windowed = TRUE;
        own.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = factory->CreateSwapChain(g_fit.device, &own, &g_fit.own);
        // Alt+Enter would put the game's swap chain, which is never presented, in full screen.
        if (SUCCEEDED(hr)) factory->MakeWindowAssociation(desc.OutputWindow, DXGI_MWA_NO_ALT_ENTER);
    }
    SafeRelease(factory);
    SafeRelease(adapter);
    SafeRelease(dxgiDevice);
    if (FAILED(hr)) {
        off("a swap chain of the fit's own on its window could not be made (" + Hex(hr) + ")");
        return;
    }
    if (!Resize(0)) {
        off("the fit's textures could not be made");
        return;
    }
    log::Line("fit: HeadStart came in after the game made its swap chain, so each frame is copied out of it and shown through a swap "
              "chain of the fit's own%s",
              leftFullscreen ? "; the game was in full screen and is shown as a borderless window covering the monitor" : "");
    Activate(sc, m, true);
}

// The monitor changed size or shape (a switch between 16:9 and 32:9): the swap
// chain's buffer and the window follow it, and the game's own resolution is
// left alone. This runs on the render thread, so the window is moved without
// waiting on the window's own thread.
void FollowMonitor() {
    if (++g_fit.presents % kMonitorCheckFrames) return;
    RECT m;
    MONITORINFO info = {sizeof(info)};
    if (GetMonitorInfoW(g_fit.monitorHandle, &info)) {
        m = info.rcMonitor;
    } else {
        // Windows can hand out new monitor handles when the display layout changes.
        log::Line("fit: the game's monitor handle is gone (error %lu); the window's monitor is read again", GetLastError());
        g_fit.monitorHandle = MonitorFromWindow(g_fit.window, MONITOR_DEFAULTTONEAREST);
        if (!MonitorRect(g_fit.monitorHandle, m)) return;
    }
    const RECT was = Monitor();
    if (EqualRect(&m, &was)) return;
    log::Line("fit: the monitor is now %ldx%ld at (%ld, %ld), was %ldx%ld", m.right - m.left, m.bottom - m.top, m.left,
         m.top, was.right - was.left, was.bottom - was.top);
    SetMonitor(m);
    if (!SizeToMonitor(0)) {
        SetMonitor(was);
        if (!SizeToMonitor(0)) {
            log::Line("fit: the swap chain cannot be sized at all; nothing is shown until the game makes a new one");
            g_fit.active = false;
            g_fitWindow = nullptr;
            return;
        }
        log::Line("fit: the picture stays sized for the %ldx%ld monitor", was.right - was.left, was.bottom - was.top);
        return;
    }
    g_fit.cropTarget = (std::min)(g_fit.cropTarget, MaxCrop());
    g_fit.crop = (std::min)(g_fit.crop, MaxCrop());
    Layout(g_fit.crop);
    LogLayout();
    SetWindowPos(g_fit.window, nullptr, m.left, m.top, m.right - m.left, m.bottom - m.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

bool Fitted(IDXGISwapChain* sc) { return g_fit.active && sc == g_fit.swapChain; }
// Fitted, with the game drawing into the fit's texture.
bool DrawsIntoFit(IDXGISwapChain* sc) { return Fitted(sc) && !g_fit.own; }

HRESULT STDMETHODCALLTYPE HookedGetBuffer(IDXGISwapChain* sc, UINT buffer, REFIID riid, void** out) {
    // A swap chain made before the hooks has buffers the game already holds;
    // the first Present fits it through a swap chain of the fit's own.
    if (::uht::bondi::d3d::GameDeviceMadeSinceHooks()) Decide(sc);
    if (!DrawsIntoFit(sc)) return g_getBuffer(sc, buffer, riid, out);
    return g_fit.frame->QueryInterface(riid, out);
}

HRESULT STDMETHODCALLTYPE HookedGetDesc(IDXGISwapChain* sc, DXGI_SWAP_CHAIN_DESC* desc) {
    const HRESULT hr = g_getDesc(sc, desc);
    if (SUCCEEDED(hr) && desc && DrawsIntoFit(sc)) {
        desc->BufferDesc.Width = g_fit.gameWidth;
        desc->BufferDesc.Height = g_fit.gameHeight;
    }
    return hr;
}

// The fit is off in its own swap chain's mode: the game's swap chain is
// presented again, stretched to the window, which still covers the monitor.
void OffOwn(const char* why) {
    log::Line("fit: off, %s; the game's own swap chain is presented again, stretched to its window", why);
    g_fit.active = false;
    g_fitWindow = nullptr;
    ReleaseTargets();
}

HRESULT STDMETHODCALLTYPE HookedResizeBuffers(IDXGISwapChain* sc, UINT count, UINT width, UINT height,
                                              DXGI_FORMAT format, UINT flags) {
    if (!Fitted(sc)) return g_resizeBuffers(sc, count, width, height, format, flags);
    if (g_fit.own) {
        // The game's own buffer is resized at its resolution: a size of 0
        // would take the window's, which covers the monitor.
        const UINT w = width ? width : g_fit.gameWidth, h = height ? height : g_fit.gameHeight;
        const DXGI_FORMAT f = format != DXGI_FORMAT_UNKNOWN ? format : g_fit.format;
        const HRESULT hr = g_resizeBuffers(sc, count, w, h, f, flags);
        if (FAILED(hr)) return hr;
        g_fit.gameWidth = w;
        g_fit.gameHeight = h;
        g_fit.format = f;
        g_fit.flags = flags;
        log::Line("fit: the game resizes its buffers to %ux%u", w, h);
        if (!Resize(0)) OffOwn("its textures could not be made at the new size");
        return S_OK;
    }
    if (width) g_fit.gameWidth = width;
    if (height) g_fit.gameHeight = height;
    if (format != DXGI_FORMAT_UNKNOWN) g_fit.format = format;
    g_fit.flags = flags;
    log::Line("fit: the game resizes its buffers to %ux%u", width, height);
    if (Resize(count)) return S_OK;
    log::Line("fit: off; the game gets its own buffers and the picture is left as the game draws it");
    g_fit.active = false;
    g_fitWindow = nullptr;
    ReleaseTargets();
    return g_resizeBuffers(sc, count, width, height, format, flags);
}

// The fit needs the window to cover the monitor, so exclusive full screen
// stays a borderless window the monitor's size.
HRESULT STDMETHODCALLTYPE HookedSetFullscreenState(IDXGISwapChain* sc, BOOL fullscreen, IDXGIOutput* output) {
    if (::uht::bondi::d3d::GameDeviceMadeSinceHooks()) Decide(sc);
    if (!Fitted(sc) || !fullscreen) return g_setFullscreenState(sc, fullscreen, output);
    log::Line("fit: full screen is shown as a borderless window covering the monitor");
    CoverMonitor(g_fit.window, Monitor());
    return S_OK;
}

HRESULT STDMETHODCALLTYPE HookedResizeTarget(IDXGISwapChain* sc, const DXGI_MODE_DESC* mode) {
    if (!Fitted(sc)) return g_resizeTarget(sc, mode);
    CoverMonitor(g_fit.window, Monitor());
    return S_OK;
}

BOOL WINAPI HookedMoveWindow(HWND window, int x, int y, int width, int height, BOOL repaint) {
    if (window != g_fitWindow.load()) return g_moveWindow(window, x, y, width, height, repaint);
    CoverMonitor(window, Monitor());
    return TRUE;
}

// The game measures the cursor against the window's client area; with the
// picture in the middle of it, the cursor is placed on the picture instead.
BOOL WINAPI HookedGetCursorPos(LPPOINT point) {
    const BOOL ok = g_getCursorPos(point);
    const HWND window = g_fitWindow.load();
    if (!ok || !point || !window) return ok;
    POINT origin = {0, 0};
    if (!ClientToScreen(window, &origin)) return ok;
    const LONG pw = g_picture[2].load(), ph = g_picture[3].load();
    if (pw <= 0 || ph <= 0) return ok;
    point->x = origin.x + MulDiv(point->x - origin.x - g_picture[0].load(), g_client[0].load(), pw);
    const float crop = g_cropShown.load();
    const float v = crop + float(point->y - origin.y - g_picture[1].load()) / ph * (1 - 2 * crop);
    point->y = origin.y + LONG(std::lround(v * g_client[1].load()));
    return ok;
}

void Draw(ID3D11RenderTargetView* target, ID3D11ShaderResourceView* source, float x, float y, float w, float h,
          ID3D11PixelShader* ps, const PassConstants& pc) {
    ID3D11ShaderResourceView* none = nullptr;
    g_fit.context->PSSetShaderResources(0, 1, &none);
    g_fit.context->OMSetRenderTargets(1, &target, nullptr);
    D3D11_VIEWPORT vp = {x, y, w, h, 0.f, 1.f};
    g_fit.context->RSSetViewports(1, &vp);
    g_fit.context->UpdateSubresource(g_fit.constants, 0, nullptr, &pc, 0, 0);
    g_fit.context->PSSetShader(ps, nullptr, 0);
    g_fit.context->PSSetShaderResources(0, 1, &source);
    g_fit.context->Draw(3, 0);
}

void** FindImport(HMODULE module, const char* dll, const char* function) {
    auto* base = reinterpret_cast<uint8_t*>(module);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), dll) != 0 || !imp->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(byName->Name, function) == 0) return reinterpret_cast<void**>(&slots->u1.Function);
        }
    }
    return nullptr;
}

template <typename T>
bool PatchImport(const char* function, T detour, T& original) {
    void** slot = FindImport(GetModuleHandleW(nullptr), "user32.dll", function);
    if (!slot) {
        log::Line("fit: the game does not import %s", function);
        return false;
    }
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
        log::Line("fit: could not unprotect the game's import of %s (error %lu)", function, GetLastError());
        return false;
    }
    original = reinterpret_cast<T>(*slot);
    *slot = reinterpret_cast<void*>(detour);
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

}  // namespace

void Start(void** vtbl) {
    if (!PatchImport("MoveWindow", &HookedMoveWindow, g_moveWindow) || !PatchImport("GetCursorPos", &HookedGetCursorPos, g_getCursorPos))
        throw std::runtime_error("the game's imports of MoveWindow and GetCursorPos could not be redirected");
    // Every original is known before any detour runs: they call each other.
    cameraunlock::hooks::CreateHookOrThrow(vtbl[kGetBuffer], reinterpret_cast<void*>(&HookedGetBuffer), reinterpret_cast<void**>(&g_getBuffer), "IDXGISwapChain::GetBuffer");
    cameraunlock::hooks::CreateHookOrThrow(vtbl[kGetDesc], reinterpret_cast<void*>(&HookedGetDesc), reinterpret_cast<void**>(&g_getDesc), "IDXGISwapChain::GetDesc");
    cameraunlock::hooks::CreateHookOrThrow(vtbl[kResizeBuffers], reinterpret_cast<void*>(&HookedResizeBuffers), reinterpret_cast<void**>(&g_resizeBuffers),
           "IDXGISwapChain::ResizeBuffers");
    cameraunlock::hooks::CreateHookOrThrow(vtbl[kResizeTarget], reinterpret_cast<void*>(&HookedResizeTarget), reinterpret_cast<void**>(&g_resizeTarget),
           "IDXGISwapChain::ResizeTarget");
    cameraunlock::hooks::CreateHookOrThrow(vtbl[kSetFullscreenState], reinterpret_cast<void*>(&HookedSetFullscreenState), reinterpret_cast<void**>(&g_setFullscreenState),
           "IDXGISwapChain::SetFullscreenState");
    g_started = true;
    cameraunlock::hooks::EnableHookOrThrow(vtbl[kGetDesc], "IDXGISwapChain::GetDesc");
    cameraunlock::hooks::EnableHookOrThrow(vtbl[kResizeBuffers], "IDXGISwapChain::ResizeBuffers");
    cameraunlock::hooks::EnableHookOrThrow(vtbl[kResizeTarget], "IDXGISwapChain::ResizeTarget");
    cameraunlock::hooks::EnableHookOrThrow(vtbl[kSetFullscreenState], "IDXGISwapChain::SetFullscreenState");
    cameraunlock::hooks::EnableHookOrThrow(vtbl[kGetBuffer], "IDXGISwapChain::GetBuffer");
    log::Line("fit: the swap chain and window hooks are in");
}

namespace {

bool BarRow(const D3D11_MAPPED_SUBRESOURCE& m, UINT row) {
    const auto* p = static_cast<const uint8_t*>(m.pData) + size_t(row) * m.RowPitch;
    for (UINT x = 0; x < g_fit.barWidth; ++x, p += 4)
        if (p[0] > kBarLevel || p[1] > kBarLevel || p[2] > kBarLevel) return false;
    return true;
}

// Reads one finished sample and moves the crop's target.
void ReadBars(ID3D11Texture2D* staging) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (g_fit.context->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) return;
    const UINT h = g_fit.barHeight;
    UINT top = 0, bottom = 0;
    while (top < h && BarRow(m, top)) ++top;
    while (bottom < h && BarRow(m, h - 1 - bottom)) ++bottom;
    g_fit.context->Unmap(staging, 0);
    if (top == h) return;  // a black frame says nothing about bars

    if (top < UINT(std::ceil(kMinBar * h)) || top > UINT(kMaxBar * h)) {
        if (g_fit.cropTarget != 0) log::Line("fit: the letterbox bars are gone");
        g_fit.subtitled = false;
        g_fit.lastBar = -1;
        g_fit.cropTarget = 0;
        return;
    }
    const UINT slack = (std::max)(1u, top / 8);
    if (bottom + slack < top && !g_fit.subtitled) {
        log::Line("fit: the bottom letterbox bar (%u rows of %u) is shorter than the top one (%u), so something is drawn "
             "in it; the bars stay until they go", bottom, h, top);
        g_fit.subtitled = true;
    }
    if (g_fit.subtitled) {
        g_fit.cropTarget = 0;
        return;
    }
    // Two samples alike, so a frame mid-cut does not move the crop. One row
    // more than measured: the row the bar's edge blurs into in the mip.
    const int bar = int((std::min)(top, bottom));
    // Dark scenery against a bar reads as bar, so while bars last the crop
    // only shrinks: the smallest bar measured is the real one.
    if (bar == g_fit.lastBar) {
        float target = (std::min)(float(bar + 1) / h, MaxCrop());
        if (g_fit.cropTarget > 0) target = (std::min)(target, g_fit.cropTarget);
        if (target != g_fit.cropTarget)
            log::Line("fit: letterbox bars of %u rows each; cropped to show the scene %ux%u", (bar + 1) << kBarMip,
                 g_fit.gameWidth, unsigned(std::lround(g_fit.gameHeight * (1 - 2 * target))));
        g_fit.cropTarget = target;
    }
    g_fit.lastBar = bar;
}

void SampleBars() {
    if (++g_fit.frameCount % kBarSampleFrames) return;
    // This slot was written kBarStaging samples ago, the oldest: read it, then reuse it.
    const int slot = g_fit.barSlot;
    if (g_fit.barPending[slot]) ReadBars(g_fit.barStaging[slot]);
    g_fit.context->CopySubresourceRegion(g_fit.barStaging[slot], 0, 0, 0, 0, g_fit.mips, kBarMip, nullptr);
    g_fit.barPending[slot] = true;
    g_fit.barSlot = (slot + 1) % kBarStaging;
}

void EaseCrop() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const double dt =
        g_fit.lastPresent.QuadPart ? double(now.QuadPart - g_fit.lastPresent.QuadPart) / freq.QuadPart : 0;
    g_fit.lastPresent = now;
    const float k = float(1 - std::exp(-dt / kCropEaseSeconds));
    const float before = g_fit.crop;
    g_fit.crop += (g_fit.cropTarget - g_fit.crop) * k;
    if (std::fabs(g_fit.crop - g_fit.cropTarget) < 1e-4f) g_fit.crop = g_fit.cropTarget;
    if (g_fit.crop != before) Layout(g_fit.crop);
}

// The frame enlarged, blurred and dimmed across the whole monitor.
void DrawBackground(float crop, float mw, float mh) {
    const float bw = float(g_fit.blurWidth), bh = float(g_fit.blurHeight);
    PassConstants pc = {{1, 1, 0, 0}, {1, 0, 0, float(kBlurMip)}};
    Draw(g_fit.blurTarget[0], g_fit.mipsView, 0, 0, bw, bh, g_fit.copy, pc);
    for (int i = 0; i < kBlurPasses; ++i) {
        pc = {{1, 1, 0, 0}, {1, 1.f / bw, 0, 0}};
        Draw(g_fit.blurTarget[1], g_fit.blurView[0], 0, 0, bw, bh, g_fit.blur, pc);
        pc = {{1, 1, 0, 0}, {1, 0, 1.f / bh, 0}};
        Draw(g_fit.blurTarget[0], g_fit.blurView[1], 0, 0, bw, bh, g_fit.blur, pc);
    }

    // The background covers the monitor: the picture scaled until it fills
    // it, cut down to the middle.
    const float contentHeight = g_fit.gameHeight * (1 - 2 * crop);
    const float cover = (std::max)(mw / g_fit.gameWidth, mh / contentHeight);
    const float su = mw / (g_fit.gameWidth * cover), sv = mh / (contentHeight * cover) * (1 - 2 * crop);
    pc = {{su, sv, (1 - su) / 2, (1 - sv) / 2}, {kBackgroundBrightness, 0, 0, 0}};
    Draw(g_fit.backBuffer, g_fit.blurView[0], 0, 0, mw, mh, g_fit.copy, pc);
}

}  // namespace

IDXGISwapChain* Present(IDXGISwapChain* sc, unsigned flags) {
    if (!g_started) return sc;
    DXGI_SWAP_CHAIN_DESC desc;
    if (IsNewGameSwapChain(sc, desc)) {
        if (g_fit.swapChain) TearDown();
        DecideLate(sc, desc);
    }
    if (!Fitted(sc) || (flags & DXGI_PRESENT_TEST)) return sc;
    FollowMonitor();
    if (!Fitted(sc)) return sc;
    if (g_fit.own) {
        ID3D11Texture2D* drawn = nullptr;
        const HRESULT hr = g_getBuffer(sc, 0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&drawn));
        if (FAILED(hr)) {
            char why[64];
            std::snprintf(why, sizeof why, "the game's buffer could not be read (0x%08lx)", static_cast<unsigned long>(hr));
            OffOwn(why);
            return sc;
        }
        // A copy between textures of different sizes is dropped without an
        // error, so a buffer the game resized past the hooks is caught here.
        D3D11_TEXTURE2D_DESC td;
        drawn->GetDesc(&td);
        if (td.Width != g_fit.gameWidth || td.Height != g_fit.gameHeight || td.Format != g_fit.format) {
            log::Line("fit: the game's buffer is now %ux%u, was %ux%u", td.Width, td.Height, g_fit.gameWidth, g_fit.gameHeight);
            g_fit.gameWidth = td.Width;
            g_fit.gameHeight = td.Height;
            g_fit.format = td.Format;
            if (!Resize(0)) {
                drawn->Release();
                OffOwn("its textures could not be made at the buffer's new size");
                return sc;
            }
        }
        g_fit.context->CopyResource(g_fit.frame, drawn);
        drawn->Release();
    }
    ID3DDeviceContextState* gameState = nullptr;
    g_fit.context->SwapDeviceContextState(g_fit.state, &gameState);

    g_fit.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_fit.context->VSSetShader(g_fit.vs, nullptr, 0);
    g_fit.context->PSSetSamplers(0, 1, &g_fit.sampler);
    g_fit.context->PSSetConstantBuffers(0, 1, &g_fit.constants);

    EaseCrop();
    const float crop = g_fit.crop;
    const float mw = float(g_client[0].load()), mh = float(g_client[1].load());
    // A picture that fills the monitor, with no bars to crop, needs only the copy.
    const bool fills = g_picture[0].load() == 0 && g_picture[1].load() == 0 && g_picture[2].load() == LONG(mw) &&
                       g_picture[3].load() == LONG(mh) && crop == 0 && MaxCrop() == 0;
    if (!fills) {
        g_fit.context->CopySubresourceRegion(g_fit.mips, 0, 0, 0, 0, g_fit.frame, 0, nullptr);
        g_fit.context->GenerateMips(g_fit.mipsView);
        if (MaxCrop() > 0) SampleBars();
        DrawBackground(crop, mw, mh);
    }
    const PassConstants pc = {{1, 1 - 2 * crop, 0, crop}, {1, 0, 0, 0}};
    Draw(g_fit.backBuffer, g_fit.frameView, float(g_picture[0].load()), float(g_picture[1].load()),
         float(g_picture[2].load()), float(g_picture[3].load()), g_fit.copy, pc);

    // Nothing of the swap chain's stays bound in the fit's state, or the next
    // ResizeBuffers fails.
    ID3D11ShaderResourceView* none = nullptr;
    g_fit.context->PSSetShaderResources(0, 1, &none);
    g_fit.context->OMSetRenderTargets(0, nullptr, nullptr);
    g_fit.context->SwapDeviceContextState(gameState, nullptr);
    gameState->Release();
    return Output();
}

}  // namespace uht::bondi::screen_fit
