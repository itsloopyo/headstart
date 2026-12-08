// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <atomic>
#include <stdexcept>
#include <cstdio>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "frame_rate.h"
#include "screen_fit.h"

namespace uht::bondi::d3d {
namespace {

namespace log = ::cameraunlock::logging;

constexpr int kPresent = 8;

using CreateDeviceFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
using CreateBothFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                                      const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);

CreateDeviceFn g_createDevice = nullptr;
CreateBothFn g_createBoth = nullptr;
PresentFn g_present = nullptr;
HANDLE g_hooksReady = nullptr;
DWORD g_holdingThread = 0;
bool g_fit = false;

std::atomic<ID3D11DeviceContext*> g_context{nullptr};
std::atomic<bool> g_gameDeviceMade{false};
IDXGISwapChain* g_lastChecked = nullptr;
bool g_loggedFirst = false;

void WaitForHooks() {
    if (GetCurrentThreadId() == g_holdingThread) return;
    if (WaitForSingleObject(g_hooksReady, 0) == WAIT_OBJECT_0) return;
    log::Line("d3d: the game makes its device; it waits for the backend's hooks");
    WaitForSingleObject(g_hooksReady, INFINITE);
}

HRESULT WINAPI HeldCreateDevice(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE s, UINT f, const D3D_FEATURE_LEVEL* l, UINT n, UINT v,
                                ID3D11Device** d, D3D_FEATURE_LEVEL* o, ID3D11DeviceContext** c) {
    WaitForHooks();
    const HRESULT hr = g_createDevice(a, t, s, f, l, n, v, d, o, c);
    if (SUCCEEDED(hr) && GetCurrentThreadId() != g_holdingThread) g_gameDeviceMade = true;
    return hr;
}

HRESULT WINAPI HeldCreateBoth(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE s, UINT f, const D3D_FEATURE_LEVEL* l, UINT n, UINT v,
                              const DXGI_SWAP_CHAIN_DESC* sd, IDXGISwapChain** sc, ID3D11Device** d, D3D_FEATURE_LEVEL* o,
                              ID3D11DeviceContext** c) {
    WaitForHooks();
    const HRESULT hr = g_createBoth(a, t, s, f, l, n, v, sd, sc, d, o, c);
    if (SUCCEEDED(hr) && GetCurrentThreadId() != g_holdingThread) g_gameDeviceMade = true;
    return hr;
}

// A swap chain presenting to a top-level window of this process, not an
// overlay's or a tool's. Each swap chain is looked at once.
bool IsGameWindowsSwapChain(IDXGISwapChain* sc) {
    g_lastChecked = sc;
    DXGI_SWAP_CHAIN_DESC desc;
    if (FAILED(sc->GetDesc(&desc)) || !desc.OutputWindow) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(desc.OutputWindow, &pid);
    return pid == GetCurrentProcessId() && !GetWindow(desc.OutputWindow, GW_OWNER) && !GetParent(desc.OutputWindow);
}

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
#ifdef UHT_DEV_INPUT
    frame_rate::NotePresent(sync);
#endif
    if (!g_context.load() && sc != g_lastChecked && IsGameWindowsSwapChain(sc)) {
        ID3D11Device* device = nullptr;
        if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device)))) {
            ID3D11DeviceContext* context = nullptr;
            device->GetImmediateContext(&context);
            device->Release();
            g_context = context;
        }
    }
    if (!g_loggedFirst) {
        g_loggedFirst = true;
        log::Line("d3d: the game presents through Direct3D 11");
    }
    return g_present(g_fit ? screen_fit::Present(sc, flags) : sc, sync, flags);
}

HWND MakeWindow() {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UniversalHeadTrackingBondiProbe";
    RegisterClassExW(&wc);
    return CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
}

}  // namespace

void HoldDevices() {
    g_hooksReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_hooksReady) throw std::runtime_error("no event to hold the game's device creation on (error " + std::to_string(GetLastError()) + ")");
    g_holdingThread = GetCurrentThreadId();
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    if (!d3d11) throw std::runtime_error("d3d11.dll could not be loaded (error " + std::to_string(GetLastError()) + ")");
    void* createDevice = reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDevice"));
    void* createBoth = reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"));
    if (!createDevice || !createBoth) throw std::runtime_error("d3d11.dll does not export its device creation functions");
    cameraunlock::hooks::InstallHookOrThrow(createDevice, reinterpret_cast<void*>(&HeldCreateDevice), reinterpret_cast<void**>(&g_createDevice), "D3D11CreateDevice");
    cameraunlock::hooks::InstallHookOrThrow(createBoth, reinterpret_cast<void*>(&HeldCreateBoth), reinterpret_cast<void**>(&g_createBoth), "D3D11CreateDeviceAndSwapChain");
}

void ReleaseDevices() {
    if (g_hooksReady) SetEvent(g_hooksReady);
}

void Start(bool fit) {
    HWND window = MakeWindow();
    if (!window) throw std::runtime_error("no window for the probe swap chain (error " + std::to_string(GetLastError()) + ")");
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = window;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level;
    const HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc,
                                                     &device, &level, &context);
    if (FAILED(hr) || !sc) {
        DestroyWindow(window);
        char code[16];
        std::snprintf(code, sizeof(code), "0x%08lx", static_cast<unsigned long>(hr));
        throw std::runtime_error(std::string("the probe swap chain could not be made (hr ") + code + ")");
    }
    void** vtable = *reinterpret_cast<void***>(sc);
    struct Release {
        IDXGISwapChain* sc;
        ID3D11Device* device;
        ID3D11DeviceContext* context;
        HWND window;
        ~Release() {
            context->Release();
            device->Release();
            sc->Release();
            DestroyWindow(window);
        }
    } release{sc, device, context, window};
    g_fit = fit;
    if (fit) screen_fit::Start(vtable);
    cameraunlock::hooks::InstallHookOrThrow(vtable[kPresent], reinterpret_cast<void*>(&HookPresent), reinterpret_cast<void**>(&g_present), "IDXGISwapChain::Present");
    log::Line("d3d: hooked Present%s", fit ? " and the swap chain for the screen fit" : "");
}

ID3D11DeviceContext* GameContext() { return g_context.load(); }

bool GameDeviceMadeSinceHooks() { return g_gameDeviceMade.load(); }

}  // namespace uht::bondi::d3d
