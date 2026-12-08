// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d9_probe.h"

#include <Windows.h>
#include <d3d9.h>

#include <cstdio>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#pragma comment(lib, "d3d9.lib")

namespace uht::gamebryo::view {
namespace {

constexpr int kResetSlot = 16;
constexpr int kPresentSlot = 17;

}  // namespace

// Read while the probe device lives: in FalloutNV its table was no longer
// readable once the device was released.
DeviceFunctions ProbeD3D9Device() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UniversalHeadTrackingGamebryoD3D9";
    RegisterClassExW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) throw std::runtime_error("no window for the D3D9 probe device: " + std::to_string(GetLastError()));
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) {
        DestroyWindow(window);
        throw std::runtime_error("Direct3DCreate9 failed");
    }
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.hDeviceWindow = window;
    // A player's Fallout 3 at bFull Screen=1 got D3DERR_DEVICELOST (0x88760868)
    // from the HAL probe and tracked nothing; the null reference device, which
    // the Criterion backend probes with, is made then.
    IDirect3DDevice9* device = nullptr;
    const HRESULT hal = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device);
    HRESULT nullRef = S_OK;
    if (FAILED(hal))
        nullRef = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device);
    void** vtable = SUCCEEDED(nullRef) ? *reinterpret_cast<void***>(device) : nullptr;
    const DeviceFunctions functions{vtable ? vtable[kPresentSlot] : nullptr, vtable ? vtable[kResetSlot] : nullptr};
    if (device) device->Release();
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (!vtable) {
        char why[160];
        std::snprintf(why, sizeof why, "the D3D9 probe device was not made: HAL 0x%08lX, null reference device 0x%08lX",
                      static_cast<unsigned long>(hal), static_cast<unsigned long>(nullRef));
        throw std::runtime_error(why);
    }
    if (FAILED(hal))
        cameraunlock::logging::Line("d3d9: the HAL probe device was not made (0x%08lX); Present and Reset read off a null reference one",
                                    static_cast<unsigned long>(hal));
    return functions;
}

}  // namespace uht::gamebryo::view
