// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_dev_shot.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

namespace uht::cry::dev {
namespace {

namespace log = cameraunlock::logging;

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn g_present = nullptr;
std::wstring g_dir;
long g_seen = -1;
unsigned g_frames = 0;

bool ReadNumber(long& value) {
    FILE* f = _wfopen((g_dir + L"\\Shot.txt").c_str(), L"r");
    if (!f) return false;
    const bool ok = std::fscanf(f, "%ld", &value) == 1;
    std::fclose(f);
    return ok;
}

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

void WriteBmp(const std::wstring& path, const std::uint8_t* src, UINT pitch, UINT w, UINT h, bool bgr) {
    const UINT row = (w * 3 + 3) & ~3u;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(row) * h);
    for (UINT y = 0; y < h; ++y) {
        const std::uint8_t* s = src + static_cast<std::size_t>(y) * pitch;
        std::uint8_t* d = pixels.data() + static_cast<std::size_t>(h - 1 - y) * row;
        for (UINT x = 0; x < w; ++x) {
            d[x * 3 + 0] = s[x * 4 + (bgr ? 0 : 2)];
            d[x * 3 + 1] = s[x * 4 + 1];
            d[x * 3 + 2] = s[x * 4 + (bgr ? 2 : 0)];
        }
    }
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof ih;
    ih.biWidth = static_cast<LONG>(w);
    ih.biHeight = static_cast<LONG>(h);
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof ih;
    fh.bfSize = static_cast<DWORD>(fh.bfOffBits + pixels.size());
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) {
        log::Line("dev: could not write %ls", path.c_str());
        return;
    }
    std::fwrite(&fh, sizeof fh, 1, f);
    std::fwrite(&ih, sizeof ih, 1, f);
    std::fwrite(pixels.data(), 1, pixels.size(), f);
    std::fclose(f);
    log::Line("dev: saved the back buffer (%ux%u) to %ls", w, h, path.c_str());
}

void Save(IDXGISwapChain* chain, const std::wstring& path) {
    ID3D11Texture2D *bb = nullptr, *resolved = nullptr, *staging = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
    if (SUCCEEDED(hr)) {
        bb->GetDevice(&device);
        device->GetImmediateContext(&ctx);
        D3D11_TEXTURE2D_DESC d{};
        bb->GetDesc(&d);
        const bool bgr = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                         d.Format == DXGI_FORMAT_B8G8R8X8_UNORM;
        const bool rgb = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        if (!bgr && !rgb) {
            log::Line("dev: the back buffer's format %d is not 8-bit RGBA or BGRA", static_cast<int>(d.Format));
        } else {
            ID3D11Texture2D* source = bb;
            if (d.SampleDesc.Count > 1) {
                D3D11_TEXTURE2D_DESC rd = d;
                rd.SampleDesc = {1, 0};
                rd.BindFlags = 0;
                rd.MiscFlags = 0;
                hr = device->CreateTexture2D(&rd, nullptr, &resolved);
                if (SUCCEEDED(hr)) {
                    ctx->ResolveSubresource(resolved, 0, bb, 0, d.Format);
                    source = resolved;
                }
            }
            D3D11_TEXTURE2D_DESC sd = d;
            sd.SampleDesc = {1, 0};
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = 0;
            sd.MiscFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&sd, nullptr, &staging);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(hr)) {
                ctx->CopyResource(staging, source);
                hr = ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m);
            }
            if (SUCCEEDED(hr)) {
                WriteBmp(path, static_cast<const std::uint8_t*>(m.pData), m.RowPitch, d.Width, d.Height, bgr);
                ctx->Unmap(staging, 0);
            }
        }
    }
    if (FAILED(hr)) log::Line("dev: reading the back buffer failed (0x%08lx)", static_cast<unsigned long>(hr));
    Release(staging);
    Release(resolved);
    Release(ctx);
    Release(device);
    Release(bb);
}

HRESULT STDMETHODCALLTYPE PresentDetour(IDXGISwapChain* chain, UINT sync, UINT flags) {
    long shot = -1;
    if (++g_frames % 10 == 0 && ReadNumber(shot)) {
        if (g_seen < 0) {
            g_seen = shot;  // what was there at startup is not a request
        } else if (shot != g_seen) {
            g_seen = shot;
            Save(chain, g_dir + L"\\Shot-" + std::to_wstring(shot) + L".bmp");
        }
    }
    return g_present(chain, sync, flags);
}

// Every DXGI swap chain in the process runs one Present, so a throwaway chain
// on a hidden window gives its address.
void* PresentAddress() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UhtCryDevShot";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return nullptr;
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    IDXGISwapChain* chain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    void* present = nullptr;
    if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd,
                                                &chain, &device, nullptr, &ctx)))
        present = (*reinterpret_cast<void***>(chain))[8];
    Release(ctx);
    Release(device);
    Release(chain);
    DestroyWindow(hwnd);
    return present;
}

}  // namespace

void StartShots() {
    g_dir = cameraunlock::os::SelfModuleDirectory();
    // A Direct3D 12 game's free look marker goes on the D3D12 overlay, which
    // hooks this same Present and cannot once the shots have it (KCD2,
    // 2026-11-04: "MH_CreateHook(Present) failed", no marker). The shots only
    // ever read a D3D11 back buffer, so a D3D12 game takes window captures.
    if (GetModuleHandleW(L"d3d12.dll")) {
        log::Line("dev: the game draws with Direct3D 12, so no shots: Present is left to the marker's overlay");
        return;
    }
    void* target = PresentAddress();
    if (!target) {
        log::Line("dev: no throwaway swap chain, so no shots");
        return;
    }
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    auto status = hooks.CreateHook(target, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_present));
    if (status == cameraunlock::hooks::HookStatus::Ok) status = hooks.EnableHook(target);
    if (status != cameraunlock::hooks::HookStatus::Ok) {
        log::Line("dev: could not hook Present: %s", cameraunlock::hooks::HookStatusToString(status));
        return;
    }
    log::Line("dev: Shot.txt beside the DLL saves the back buffer");
}

}  // namespace uht::cry::dev
