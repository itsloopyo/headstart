// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_frame.h"

#include <Windows.h>
#include <d3d9.h>

#include <fstream>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::aurora::dev {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

constexpr int kPresentSlot = 17;
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);

std::wstring g_folder;
PresentFn g_present = nullptr;

void SaveIfAsked(IDirect3DDevice9* device) {
    const std::wstring request = g_folder + L"\\CameraUnlockFrame.request";
    if (GetFileAttributesW(request.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    DeleteFileW(request.c_str());
    IDirect3DSurface9* back = nullptr;
    IDirect3DSurface9* resolved = nullptr;
    IDirect3DSurface9* copy = nullptr;
    D3DSURFACE_DESC desc{};
    D3DLOCKED_RECT lock{};
    bool ok =
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&desc)) &&
        (desc.Format == D3DFMT_X8R8G8B8 || desc.Format == D3DFMT_A8R8G8B8) &&
        SUCCEEDED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr)) &&
        SUCCEEDED(device->StretchRect(back, nullptr, resolved, nullptr, D3DTEXF_NONE)) &&
        SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
        SUCCEEDED(device->GetRenderTargetData(resolved, copy)) && SUCCEEDED(copy->LockRect(&lock, nullptr, D3DLOCK_READONLY));
    if (ok) {
        BITMAPFILEHEADER file{};
        BITMAPINFOHEADER info{};
        info.biSize = sizeof(info);
        info.biWidth = static_cast<LONG>(desc.Width);
        info.biHeight = -static_cast<LONG>(desc.Height);
        info.biPlanes = 1;
        info.biBitCount = 32;
        file.bfType = 0x4D42;
        file.bfOffBits = sizeof(file) + sizeof(info);
        file.bfSize = file.bfOffBits + desc.Width * desc.Height * 4;
        std::ofstream out(g_folder + L"\\CameraUnlockFrame.bmp", std::ios::binary);
        out.write(reinterpret_cast<const char*>(&file), sizeof(file));
        out.write(reinterpret_cast<const char*>(&info), sizeof(info));
        for (UINT row = 0; row < desc.Height; ++row) out.write(static_cast<const char*>(lock.pBits) + row * lock.Pitch, desc.Width * 4);
        out.close();
        ok = !out.fail();
        copy->UnlockRect();
    }
    log::Line("dev: presented frame %s (%ux%u format %d)", ok ? "saved" : "NOT saved", desc.Width, desc.Height, static_cast<int>(desc.Format));
    if (copy) copy->Release();
    if (resolved) resolved->Release();
    if (back) back->Release();
}

HRESULT STDMETHODCALLTYPE Present(IDirect3DDevice9* device, const RECT* source, const RECT* destination, HWND window, const RGNDATA* dirty) {
    SaveIfAsked(device);
    return g_present(device, source, destination, window, dirty);
}

void* PresentOfOwnDevice() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UhtAuroraFrameProbe";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) throw std::runtime_error("no window for the probe device");
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) throw std::runtime_error("Direct3DCreate9 failed");
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.hDeviceWindow = window;
    IDirect3DDevice9* device = nullptr;
    const HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, &device);
    void* present = device ? (*reinterpret_cast<void***>(device))[kPresentSlot] : nullptr;
    if (device) device->Release();
    d3d->Release();
    DestroyWindow(window);
    if (FAILED(hr)) throw std::runtime_error("the probe device was not made: " + std::to_string(static_cast<unsigned>(hr)));
    return present;
}

}  // namespace

void StartFrameGrab(const std::wstring& dir) {
    g_folder = dir;
    void* const present = PresentOfOwnDevice();
    hooks::InstallHookOrThrow(present, reinterpret_cast<void*>(&Present), reinterpret_cast<void**>(&g_present), "IDirect3DDevice9::Present");
    log::Line("dev: IDirect3DDevice9::Present at %p is hooked: presented frames are saved on request", present);
}

}  // namespace uht::aurora::dev
