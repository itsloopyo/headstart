// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <MinHook.h>
#include <d3d9on12.h>

#include "gpu12.h"

namespace uht::test {

// A Direct3D 9 game on Windows' software renderer, by way of its Direct3D 12.
struct Gpu9 {
    static constexpr UINT kWidth = 80, kHeight = 40;
    Gpu12 under;
    ComPtr<IDirect3D9> d3d;
    ComPtr<IDirect3DDevice9> device;
    D3DPRESENT_PARAMETERS present{};

    explicit Gpu9(D3DFORMAT screen = D3DFMT_X8R8G8B8) {
        D3D9ON12_ARGS args{};
        args.Enable9On12 = TRUE;
        args.pD3D12Device = under.device.Get();
        args.ppD3D12Queues[0] = under.queue.Get();
        args.NumQueues = 1;
        d3d.Attach(Direct3DCreate9On12(D3D_SDK_VERSION, &args, 1));
        if (!d3d) throw std::runtime_error("no Direct3D 9 on Direct3D 12");
        present.Windowed = TRUE;
        present.SwapEffect = D3DSWAPEFFECT_DISCARD;
        present.BackBufferFormat = screen;
        present.BackBufferWidth = kWidth;
        present.BackBufferHeight = kHeight;
        present.hDeviceWindow = GetDesktopWindow();
        Must(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, present.hDeviceWindow,
                               D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_NOWINDOWCHANGES, &present, &device),
             "CreateDevice");
    }

    ComPtr<IDirect3DSurface9> Target(int w, int h, D3DFORMAT format = D3DFMT_A8R8G8B8, D3DMULTISAMPLE_TYPE samples = D3DMULTISAMPLE_NONE) {
        ComPtr<IDirect3DSurface9> t;
        Must(device->CreateRenderTarget(static_cast<UINT>(w), static_cast<UINT>(h), format, samples, 0, FALSE, &t, nullptr), "CreateRenderTarget");
        return t;
    }
    ComPtr<IDirect3DSurface9> Surface(const Image& i, D3DFORMAT format = D3DFMT_A8R8G8B8) {
        ComPtr<IDirect3DSurface9> filled, t = Target(i.w, i.h, format);
        Must(device->CreateOffscreenPlainSurface(static_cast<UINT>(i.w), static_cast<UINT>(i.h), format, D3DPOOL_SYSTEMMEM, &filled, nullptr), "CreateOffscreenPlainSurface");
        D3DLOCKED_RECT at{};
        Must(filled->LockRect(&at, nullptr, 0), "LockRect");
        for (int y = 0; y < i.h; ++y) {
            auto* const row = reinterpret_cast<D3DCOLOR*>(static_cast<char*>(at.pBits) + static_cast<std::ptrdiff_t>(y) * at.Pitch);
            for (int x = 0; x < i.w; ++x) {
                const Px p = i.At(x, y);
                row[x] = D3DCOLOR_ARGB(p.a, p.r, p.g, p.b);
            }
        }
        filled->UnlockRect();
        Must(device->UpdateSurface(filled.Get(), nullptr, t.Get(), nullptr), "UpdateSurface");
        return t;
    }
    Image Read(IDirect3DSurface9* t) {
        D3DSURFACE_DESC desc;
        t->GetDesc(&desc);
        ComPtr<IDirect3DSurface9> read;
        Must(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &read, nullptr), "CreateOffscreenPlainSurface");
        Must(device->GetRenderTargetData(t, read.Get()), "GetRenderTargetData");
        D3DLOCKED_RECT at{};
        Must(read->LockRect(&at, nullptr, D3DLOCK_READONLY), "LockRect");
        Image i(static_cast<int>(desc.Width), static_cast<int>(desc.Height));
        for (int y = 0; y < i.h; ++y) {
            const auto* const row = reinterpret_cast<const D3DCOLOR*>(static_cast<const char*>(at.pBits) + static_cast<std::ptrdiff_t>(y) * at.Pitch);
            for (int x = 0; x < i.w; ++x) i.Set(x, y, {int(row[x] >> 16 & 255), int(row[x] >> 8 & 255), int(row[x] & 255), int(row[x] >> 24)});
        }
        read->UnlockRect();
        return i;
    }
};

// The device as a player leaves it who switches away from a game that has the screen to itself, until this goes: from the
// start, or from the first copy or the first read of a picture on. MinHook is to be initialised.
class LostDevice {
public:
    enum class From { Start, Copy, Read };
    explicit LostDevice(IDirect3DDevice9* device, From from = From::Start) {
        void** const table = *reinterpret_cast<void***>(device);
        s_lost = from == From::Start;
        Answer(cooperative_, table[3], reinterpret_cast<void*>(&Cooperative));
        if (from == From::Copy) Answer(called_, table[34], reinterpret_cast<void*>(&NotCopied));
        else
            Answer(called_, table[32], reinterpret_cast<void*>(&NotRead));
    }
    ~LostDevice() {
        MH_RemoveHook(cooperative_);
        MH_RemoveHook(called_);
    }
    LostDevice(const LostDevice&) = delete;
    LostDevice& operator=(const LostDevice&) = delete;

private:
    static HRESULT Lose() {
        s_lost = true;
        return D3DERR_DEVICELOST;
    }
    static HRESULT __stdcall Cooperative(IDirect3DDevice9*) { return s_lost ? D3DERR_DEVICELOST : D3D_OK; }
    static HRESULT __stdcall NotRead(IDirect3DDevice9*, IDirect3DSurface9*, IDirect3DSurface9*) { return Lose(); }
    static HRESULT __stdcall NotCopied(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE) { return Lose(); }
    static void Answer(void*& at, void* function, void* with) {
        at = function;
        if (MH_CreateHook(at, with, nullptr) != MH_OK || MH_EnableHook(at) != MH_OK) throw std::runtime_error("the device could not be made to look lost");
    }
    void* cooperative_ = nullptr;
    void* called_ = nullptr;
    static inline bool s_lost = false;
};

}  // namespace uht::test
