// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_fxaa.h"

#include <Windows.h>
#include <d3d9.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/logging/file_log.h>

#include "config.h"
#include "feature_log.h"
#include "profile_shared.h"
#include "rw_d3d9_reset.h"
#include "rw_fxaa_shader.h"
#include "rw_hook.h"
#include "rw_live.h"
#include "memory.h"

namespace uht::rw::fxaa {
namespace {

namespace log = cameraunlock::logging;

constexpr auto kDeviceTimeout = std::chrono::seconds(180);

struct Corner {
    float x, y, z, w, u, v;
};

template <class T>
void Drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[160];
        std::snprintf(text, sizeof text, "%s failed (HRESULT 0x%08lX)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
}

void* ResetOf(IDirect3DDevice9* device, const std::string& value) {
    const auto table = mem::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(device));
    const auto reset = table ? mem::Read<std::uintptr_t>(*table + d3d9_reset::kResetSlot * sizeof(void*)) : std::nullopt;
    if (!reset) {
        char text[96];
        std::snprintf(text, sizeof text, " holds %p, which is not an object with a readable method table", static_cast<void*>(device));
        throw std::runtime_error(value + text);
    }
    return reinterpret_cast<void*>(*reset);
}

// deviceValue and code are written by Start before anything reads them; the
// rest is touched only on the game's render thread, from the hook on.
struct State {
    std::string deviceValue;
    fxaa_shader::Compiled code;
    IDirect3DDevice9* device = nullptr;
    IDirect3DVertexShader9* vertex = nullptr;
    IDirect3DPixelShader9* pixel = nullptr;
    IDirect3DVertexDeclaration9* declaration = nullptr;
    IDirect3DStateBlock9* saved = nullptr;
    // The copy of the render target the pass reads, matched to it.
    IDirect3DTexture9* copy = nullptr;
    IDirect3DSurface9* copySurface = nullptr;
    UINT width = 0, height = 0;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    bool lost = false;
    bool drawnOnce = false;
};

State* g = nullptr;
std::atomic<bool> g_on{false};
std::atomic<bool> g_stopped{false};
std::atomic<bool> g_hooking{false};
std::atomic<bool> g_hooked{false};
std::mutex g_saying;
void* g_beforeOriginal = nullptr;
// The Reset that CheckDevice found and d3d9_reset listens on.
void* g_reset = nullptr;
profile::Fxaa g_where;

// D3DPOOL_DEFAULT: has to go before the game's Reset, and is made again for
// the size the next frame is drawn at.
void DropCopy() {
    Drop(g->copySurface);
    Drop(g->copy);
    g->width = g->height = 0;
    g->format = D3DFMT_UNKNOWN;
}

// Under the lock, so the last feature line written matches the setting and
// the hook as they stand.
void Say() {
    std::lock_guard<std::mutex> held(g_saying);
    if (g_stopped) return;
    if (!g_on) feature::Off("fxaa", "Fxaa is off for this game");
    else if (g_hooked) feature::On("fxaa");
}

void Stop(const std::string& why) {
    std::lock_guard<std::mutex> held(g_saying);
    g_stopped = true;
    feature::Off("fxaa", why);
}

// The state block goes too: D3D9 asks for state blocks to be released before Reset.
void BeforeReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS*) {
    if (device != g->device || (!g->copy && !g->saved)) return;
    DropCopy();
    Drop(g->saved);
    log::Line("fxaa: the game resets its device; the pass let go of its copy of the frame first");
}

void Fit(const D3DSURFACE_DESC& target) {
    if (g->copy && target.Width == g->width && target.Height == g->height && target.Format == g->format) return;
    DropCopy();
    Check(g->device->CreateTexture(target.Width, target.Height, 1, D3DUSAGE_RENDERTARGET, target.Format, D3DPOOL_DEFAULT, &g->copy, nullptr),
          "CreateTexture (the FXAA pass's copy of the frame)");
    Check(g->copy->GetSurfaceLevel(0, &g->copySurface), "GetSurfaceLevel (the FXAA pass's copy)");
    g->width = target.Width;
    g->height = target.Height;
    g->format = target.Format;
    log::Line("fxaa: the pass runs on a %ux%u render target (format %d, multisample %d)", target.Width, target.Height,
              static_cast<int>(target.Format), static_cast<int>(target.MultiSampleType));
}

void MakeShaders(IDirect3DDevice9* device) {
    Check(device->CreateVertexShader(reinterpret_cast<const DWORD*>(g->code.vertex.data()), &g->vertex), "CreateVertexShader (FXAA)");
    Check(device->CreatePixelShader(reinterpret_cast<const DWORD*>(g->code.pixel.data()), &g->pixel), "CreatePixelShader (FXAA)");
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END(),
    };
    Check(device->CreateVertexDeclaration(elements, &g->declaration), "CreateVertexDeclaration (FXAA)");
}

// The game's render target into the pass's copy, made to match it first.
void CopyFrame(IDirect3DDevice9* device) {
    IDirect3DSurface9* target = nullptr;
    Check(device->GetRenderTarget(0, &target), "GetRenderTarget");
    D3DSURFACE_DESC desc{};
    const HRESULT described = target->GetDesc(&desc);
    if (FAILED(described)) target->Release();
    Check(described, "GetDesc (the render target)");
    try {
        Fit(desc);
        Check(device->StretchRect(target, nullptr, g->copySurface, nullptr, D3DTEXF_NONE), "StretchRect (the frame into the FXAA copy)");
    } catch (...) {
        target->Release();
        throw;
    }
    target->Release();
}

// The state the pass draws with: the whole target, no depth, blending, fog or
// clipping, the copy sampled linearly, and the FXAA shaders.
void SetPassState(IDirect3DDevice9* device) {
    const D3DVIEWPORT9 full{0, 0, g->width, g->height, 0.0f, 1.0f};
    device->SetViewport(&full);
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_WRAP0, 0);
    device->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xFFFFFFFF);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    device->SetTexture(0, g->copy);
    device->SetVertexDeclaration(g->declaration);
    device->SetVertexShader(g->vertex);
    device->SetPixelShader(g->pixel);
    const float w = static_cast<float>(g->width), h = static_cast<float>(g->height);
    const float halfPixel[4] = {-1.0f / w, 1.0f / h, 0, 0};
    const float pixel[4] = {1.0f / w, 1.0f / h, 0, 0};
    device->SetVertexShaderConstantF(0, halfPixel, 1);
    device->SetPixelShaderConstantF(0, pixel, 1);
}

void Draw() {
    const std::optional<double> held = live::Number(g->deviceValue);
    auto* const device = reinterpret_cast<IDirect3DDevice9*>(static_cast<std::uintptr_t>(held.value_or(0)));
    if (!device) return;
    if (device != g->device) {
        // The game made another device: what was made on the old one goes with it.
        // Only a device whose Reset is the one listened on can hold the copy safely.
        if (ResetOf(device, g->deviceValue) != g_reset) throw std::runtime_error("the game made a new device whose Reset is not the one the pass listens on");
        DropCopy();
        Drop(g->saved);
        Drop(g->declaration);
        Drop(g->pixel);
        Drop(g->vertex);
        if (g->device) log::Line("fxaa: the game made a new device (%p, was %p)", static_cast<void*>(device), static_cast<void*>(g->device));
        g->device = device;
    }
    // A lost device draws nothing until the game resets it.
    if (const HRESULT coop = device->TestCooperativeLevel(); coop != D3D_OK) {
        if (!g->lost) log::Line("fxaa: the device is lost (HRESULT 0x%08lX); no pass until the game resets it", static_cast<unsigned long>(coop));
        g->lost = true;
        return;
    }
    if (g->lost) log::Line("fxaa: the device is back; the pass runs again");
    g->lost = false;

    if (!g->vertex) MakeShaders(device);
    CopyFrame(device);
    if (!g->saved) Check(device->CreateStateBlock(D3DSBT_ALL, &g->saved), "CreateStateBlock");
    else Check(g->saved->Capture(), "the state block's Capture");
    SetPassState(device);
    const Corner quad[4] = {{-1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 1, 0}, {-1, -1, 0, 1, 0, 1}, {1, -1, 0, 1, 1, 1}};
    const HRESULT drawn = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Corner));
    const HRESULT put = g->saved->Apply();
    Check(drawn, "DrawPrimitiveUP (FXAA)");
    Check(put, "the saved state block's Apply");
    if (!g->drawnOnce) log::Line("fxaa: the first pass is drawn");
    g->drawnOnce = true;
}

// From the hook, on the render thread. A failure stops the pass for the
// session and says why; the game's frame goes on as the game draws it.
// noexcept: nothing may unwind through BeforeEntry, which has no frame.
void __cdecl RunPass() noexcept {
    if (!g_on.load(std::memory_order_relaxed) || g_stopped.load(std::memory_order_relaxed)) return;
    try {
        Draw();
    } catch (const std::exception& e) {
        log::Line("fxaa: the pass stopped for this session: %s", e.what());
        Stop(std::string("the pass failed: ") + e.what());
    }
}

__declspec(naked) void BeforeEntry() {
    __asm {
        pushad
        pushfd
        sub esp, 108
        fnsave [esp]
        call RunPass
        frstor [esp]
        add esp, 108
        popfd
        popad
        jmp dword ptr [g_beforeOriginal]
    }
}

// The value holds an IDirect3DDevice9 when its Reset lies in d3d9.dll.
void CheckDevice(IDirect3DDevice9* device, const std::string& value) {
    void* const reset = ResetOf(device, value);
    g_reset = reset;
    HMODULE owner = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(reset), &owner) &&
        owner == GetModuleHandleW(L"d3d9.dll"))
        return;
    wchar_t path[MAX_PATH] = L"no module";
    if (owner) GetModuleFileNameW(owner, path, MAX_PATH);
    char text[160];
    std::snprintf(text, sizeof text, " holds %p, whose Reset (%p) lies in ", static_cast<void*>(device), reset);
    throw std::runtime_error(value + text + uht::profile::Narrow(path) + ", not d3d9.dll");
}

void Hook(const profile::Fxaa& x) {
    const auto deadline = std::chrono::steady_clock::now() + kDeviceTimeout;
    IDirect3DDevice9* device = nullptr;
    for (;;) {
        device = reinterpret_cast<IDirect3DDevice9*>(static_cast<std::uintptr_t>(live::Number(x.device).value_or(0)));
        if (device) break;
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error(x.device + " held no device within 180 s");
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    CheckDevice(device, x.device);
    d3d9_reset::Listen(device, &BeforeReset);
    const std::uintptr_t target = live::FunctionAddress(x.before);
    HookFunction(x.before, reinterpret_cast<void*>(&BeforeEntry), g_beforeOriginal);
    log::Line("fxaa: the pass goes on as the game calls %s (%p), before its HUD; device %p", x.before.c_str(), reinterpret_cast<void*>(target),
              static_cast<void*>(device));
}

// The hooks go in the first time Fxaa is on, so a game that leaves it off
// keeps its HUD call and Reset untouched.
void HookOnce() {
    if (g_hooking.exchange(true)) return;
    std::thread([] {
        try {
            Hook(g_where);
        } catch (const std::exception& e) {
            Stop(std::string("the pass could not be put in: ") + e.what());
            return;
        }
        g_hooked = true;
        Say();
    }).detach();
}

}  // namespace

void Start(const profile::Profile& p, bool on) {
    g = new State();
    g->deviceValue = p.fxaa->device;
    g_where = *p.fxaa;
    g_on = on;
    try {
        g->code = fxaa_shader::Compile();
    } catch (const std::exception& e) {
        Stop(e.what());
        return;
    }
    config::Listen([](const Config& c) {
        if (c.fxaa == g_on.exchange(c.fxaa)) return;
        log::Line("fxaa: Fxaa is now %s", c.fxaa ? "on" : "off");
        if (c.fxaa) HookOnce();
        Say();
    });
    if (on) HookOnce();
    Say();
}

}  // namespace uht::rw::fxaa
