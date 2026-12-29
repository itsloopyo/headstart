// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d9_bridge.h"

#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "d3d11_state.h"
#include "d3d9_check.h"

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

// The one whose bytes are in the same order.
DXGI_FORMAT FormatOf(D3DFORMAT format, BridgeD3D9::Order order) {
    switch (format) {
        case D3DFMT_A8R8G8B8: return order == BridgeD3D9::Order::RedLast ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        // Direct3D 11 reads what it has for alpha as 1.
        case D3DFMT_X8R8G8B8:
            if (order == BridgeD3D9::Order::Theirs) return DXGI_FORMAT_B8G8R8X8_UNORM;
            break;
        default: break;
    }
    throw std::runtime_error("3D: no picture of D3DFORMAT " + std::to_string(format) + " is carried to Direct3D 11");
}

}  // namespace

BridgeD3D9::BridgeD3D9(IDirect3DDevice9* device, D3D_DRIVER_TYPE on, Order order, Way way) : order_(order), device_(device) {
    d3d11::Check(D3D11CreateDevice(nullptr, on, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device11_, nullptr, &context11_),
                 "D3D11CreateDevice (for a Direct3D 9 game)");
    if (way == Way::Memory) return;
    if (order != Order::Theirs) throw std::logic_error("a shared picture comes out in the order of its own colours");
    try {
        shared_ = std::make_unique<SharedD3D9>(device, device11_.Get(), kPictures);
    } catch (const std::exception& e) {
        if (d3d9::Lost(device)) throw;
        ByMemory(e.what());
    }
}

void BridgeD3D9::ByMemory(const std::string& why) {
    shared_.reset();
    cameraunlock::logging::Line("vr: the pictures go to Direct3D 11 by way of memory: %s", why.c_str());
}

void BridgeD3D9::Carry(const std::array<IDirect3DSurface9*, kPictures>& pictures) {
    if (shared_) try {
        shared_->Carry(pictures.data());
        if (!std::exchange(said_, true))
            cameraunlock::logging::Line("vr: the pictures go to Direct3D 11 without leaving the graphics card, as the game's device is a Direct3D 9Ex one");
        return;
    } catch (const std::exception& e) {
        // Memory is no way round a Direct3D 11 device that is gone.
        if (d3d9::Lost(device_.Get()) || FAILED(device11_->GetDeviceRemovedReason())) throw;
        ByMemory(e.what());
    }
    for (std::size_t i = 0; i < kPictures; ++i)
        if (pictures[i]) Send(pictures[i], sent_[next_][i], resolved_[i]);
    next_ = 1 - next_;
    bool any = false;
    for (std::size_t i = 0; i < kPictures; ++i) any |= came_[i] = Bring(sent_[next_][i], out_[i]);
    if (any) context11_->Flush();
}

void BridgeD3D9::Send(IDirect3DSurface9* picture, Sent& to, ComPtr<IDirect3DSurface9>& resolved) {
    D3DSURFACE_DESC desc;
    d3d9::Check(picture->GetDesc(&desc), "GetDesc (a picture to carry)");
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        D3DSURFACE_DESC had{};
        if (resolved) resolved->GetDesc(&had);
        if (had.Width != desc.Width || had.Height != desc.Height || had.Format != desc.Format) {
            resolved.Reset();
            d3d9::Check(device_->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr),
                        "CreateRenderTarget (a picture to carry)");
        }
        d3d9::Check(device_->StretchRect(picture, nullptr, resolved.Get(), nullptr, D3DTEXF_NONE), "StretchRect (a picture to carry)");
        picture = resolved.Get();
    }
    if (!to.memory || to.desc.Width != desc.Width || to.desc.Height != desc.Height || to.desc.Format != desc.Format) {
        to = {};
        d3d9::Check(device_->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &to.memory, nullptr),
                    "CreateOffscreenPlainSurface (a picture to carry)");
        to.desc = desc;
    }
    d3d9::Check(device_->GetRenderTargetData(picture, to.memory.Get()), "GetRenderTargetData");
    to.filled = true;
}

bool BridgeD3D9::Bring(Sent& from, Out& to) {
    if (!std::exchange(from.filled, false)) return false;
    const DXGI_FORMAT format = FormatOf(from.desc.Format, order_);
    if (to.width != from.desc.Width || to.height != from.desc.Height || to.format != format) {
        to = {};
        CD3D11_TEXTURE2D_DESC desc(format, from.desc.Width, from.desc.Height, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        d3d11::Check(device11_->CreateTexture2D(&desc, nullptr, &to.texture), "CreateTexture2D (a picture carried)");
        ComPtr<IDXGIResource> resource;
        d3d11::Check(to.texture.As(&resource), "the carried picture's IDXGIResource");
        d3d11::Check(resource->GetSharedHandle(&to.handle), "GetSharedHandle (a picture carried)");
        to.width = from.desc.Width, to.height = from.desc.Height, to.format = format;
    }
    D3DLOCKED_RECT at{};
    d3d9::Check(from.memory->LockRect(&at, nullptr, D3DLOCK_READONLY), "LockRect (a picture to carry)");
    context11_->UpdateSubresource(to.texture.Get(), 0, nullptr, at.pBits, static_cast<UINT>(at.Pitch), 0);
    from.memory->UnlockRect();
    return true;
}

}  // namespace uht::stereo
