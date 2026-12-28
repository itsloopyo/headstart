// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/dev_shot_dxgi.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "combine/dev_shot_file.h"

namespace uht::saber::combine::dev {
namespace {

namespace log = cameraunlock::logging;

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn g_present = nullptr;
ShotRequests g_requests;

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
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
                const bool written =
                    WriteBmp(path, static_cast<const std::uint8_t*>(m.pData), m.RowPitch, d.Width, d.Height, bgr);
                ctx->Unmap(staging, 0);
                if (written) log::Line("dev: saved the back buffer (%ux%u) to %ls", d.Width, d.Height, path.c_str());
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
    if (const std::optional<std::wstring> path = g_requests.Poll()) Save(chain, *path);
    return g_present(chain, sync, flags);
}

// Every DXGI swap chain in the process runs one Present, so a throwaway chain
// on a hidden window gives its address.
void* PresentAddress() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UhtSaberDevShot";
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

void StartDxgiShots() {
    g_requests.Start();
    if (!g_requests.Asked()) return;
    void* target = PresentAddress();
    if (!target) {
        log::Line("dev: no throwaway swap chain, so no shots");
        return;
    }
    HookPresent(target, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_present));
}

}  // namespace uht::saber::combine::dev
