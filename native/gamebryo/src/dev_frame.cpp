// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_frame.h"

#include <Windows.h>

#include <fstream>

#include <cameraunlock/logging/file_log.h>

#include "dev_trace.h"

namespace uht::gamebryo::dev {
namespace {

std::wstring g_folder;

}  // namespace

void SetFrameFolder(const std::wstring& dir) { g_folder = dir; }

void SavePresentedFrameIfAsked(IDirect3DDevice9* device) {
    if (g_folder.empty()) return;
    TraceFrameIfAsked(device, g_folder);
    const std::wstring request = g_folder + L"\\CameraUnlockFrame.request";
    if (GetFileAttributesW(request.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    DeleteFileW(request.c_str());
    IDirect3DSurface9* back = nullptr;
    IDirect3DSurface9* resolved = nullptr;
    IDirect3DSurface9* copy = nullptr;
    D3DSURFACE_DESC desc{};
    D3DLOCKED_RECT lock{};
    const bool ok =
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&desc)) &&
        SUCCEEDED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved,
                                             nullptr)) &&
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
        for (UINT row = 0; row < desc.Height; ++row)
            out.write(static_cast<const char*>(lock.pBits) + row * lock.Pitch, desc.Width * 4);
        copy->UnlockRect();
    }
    cameraunlock::logging::Line("dev: presented frame %s (%ux%u format %d)", ok ? "saved" : "NOT saved", desc.Width,
                                desc.Height, static_cast<int>(desc.Format));
    if (copy) copy->Release();
    if (resolved) resolved->Release();
    if (back) back->Release();
}

}  // namespace uht::gamebryo::dev
