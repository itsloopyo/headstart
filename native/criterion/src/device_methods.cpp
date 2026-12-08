// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "device_methods.h"

#include <cstdio>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::criterion::device {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

// One probe device's methods, made with `flags` on the null reference device
// (no adapter's state is touched), then on the adapter.
HRESULT ProbeOne(IDirect3D9* d3d, HWND window, DWORD flags, Methods& m, Threading t) {
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    IDirect3DDevice9* device = nullptr;
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, window, flags, &pp, &device);
    if (FAILED(hr) || !device) hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, flags, &pp, &device);
    if (FAILED(hr) || !device) return FAILED(hr) ? hr : E_POINTER;
    void** table = *reinterpret_cast<void***>(device);
    for (int i = 0; i < kHookedCount; ++i) m.at[i][t] = table[kHooked[i]];
    device->Release();
    return S_OK;
}

std::string Hex(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08lX", static_cast<unsigned long>(hr));
    return text;
}

}  // namespace

void* const (&Methods::Of(int method) const)[kThreadings] {
    for (int i = 0; i < kHookedCount; ++i)
        if (kHooked[i] == method) return at[i];
    throw std::logic_error("method " + std::to_string(method) + " is not one the backend hooks");
}

Methods Probe() {
    HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
    if (!d3d9) throw std::runtime_error("d3d9.dll is not loaded in the game");
    using CreateFn = IDirect3D9*(WINAPI*)(UINT);
    const auto create = reinterpret_cast<CreateFn>(GetProcAddress(d3d9, "Direct3DCreate9"));
    if (!create) throw std::runtime_error("d3d9.dll exports no Direct3DCreate9");
    IDirect3D9* d3d = create(D3D_SDK_VERSION);
    if (!d3d) throw std::runtime_error("Direct3DCreate9 made nothing");
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UhtCriterionProbe";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        const DWORD error = GetLastError();
        d3d->Release();
        throw std::runtime_error("cannot register the probe device's window class: error " + std::to_string(error));
    }
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) {
        const DWORD error = GetLastError();
        d3d->Release();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        throw std::runtime_error("no window for the probe device: error " + std::to_string(error));
    }
    Methods m;
    const HRESULT single = ProbeOne(d3d, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, m, kSingle);
    const HRESULT multi = ProbeOne(d3d, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, m, kMulti);
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (FAILED(single) || FAILED(multi))
        throw std::runtime_error("no probe device could be made (single-threaded " + Hex(single) + ", multithreaded " + Hex(multi) + ")");
    return m;
}

void Hook(void* target, void* detour, void** original, const char* what) {
    hooks::InstallHookOrThrow(target, detour, original, what);
    log::Line("view: hooked %s at %p", what, target);
}

}  // namespace uht::criterion::device
