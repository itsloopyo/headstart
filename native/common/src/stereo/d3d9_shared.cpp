// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d9_shared.h"

#include <dxgi.h>

#include <stdexcept>
#include <string>
#include <utility>

#include "d3d11_state.h"
#include "d3d9_check.h"

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

LUID AdapterOf(IDirect3DDevice9* device) {
    ComPtr<IDirect3DDevice9Ex> ex;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&ex)))) throw std::runtime_error("the game's device is not a Direct3D 9Ex one");
    ComPtr<IDirect3D9> d3d;
    d3d9::Check(device->GetDirect3D(&d3d), "GetDirect3D");
    ComPtr<IDirect3D9Ex> d3dEx;
    d3d9::Check(d3d.As(&d3dEx), "IDirect3D9Ex");
    D3DDEVICE_CREATION_PARAMETERS made{};
    d3d9::Check(device->GetCreationParameters(&made), "GetCreationParameters");
    LUID adapter{};
    d3d9::Check(d3dEx->GetAdapterLUID(made.AdapterOrdinal, &adapter), "GetAdapterLUID");
    return adapter;
}

LUID AdapterOf(ID3D11Device* device) {
    ComPtr<IDXGIDevice> dxgi;
    d3d11::Check(device->QueryInterface(IID_PPV_ARGS(&dxgi)), "IDXGIDevice");
    ComPtr<IDXGIAdapter> adapter;
    d3d11::Check(dxgi->GetAdapter(&adapter), "GetAdapter");
    DXGI_ADAPTER_DESC desc{};
    d3d11::Check(adapter->GetDesc(&desc), "GetDesc (an adapter)");
    return desc.AdapterLuid;
}

// Windows gives a card that hangs two seconds before it resets it, and the query then says so. This is for one that never does.
constexpr ULONGLONG kLongestWaitMs = 3000;

template <typename Ask>
HRESULT Await(Ask ask) {
    const ULONGLONG began = GetTickCount64();
    HRESULT is;
    while ((is = ask()) == S_FALSE) {
        if (GetTickCount64() - began > kLongestWaitMs) throw std::runtime_error("the graphics card did not finish with a shared picture");
        SwitchToThread();
    }
    return is;
}

}  // namespace

SharedD3D9::SharedD3D9(IDirect3DDevice9* device, ID3D11Device* device11, std::size_t pictures)
    : device_(device), device11_(device11), came_(pictures) {
    const LUID theirs = AdapterOf(device), ours = AdapterOf(device11);
    if (theirs.LowPart != ours.LowPart || theirs.HighPart != ours.HighPart) throw std::runtime_error("the game draws on another graphics card");
    device11->GetImmediateContext(&context11_);
    const D3D11_QUERY_DESC event{D3D11_QUERY_EVENT, 0};
    for (Turn& turn : turns_) {
        turn.pictures.resize(pictures);
        d3d9::Check(device->CreateQuery(D3DQUERYTYPE_EVENT, &turn.drawn), "CreateQuery (a shared picture)");
        d3d11::Check(device11->CreateQuery(&event, &turn.read), "CreateQuery (a shared picture)");
    }
}

void SharedD3D9::Fit(Both& both, const D3DSURFACE_DESC& desc) {
    if (both.to && both.width == desc.Width && both.height == desc.Height) return;
    both = {};
    if (desc.Format != D3DFMT_A8R8G8B8) throw std::runtime_error("a picture of D3DFORMAT " + std::to_string(desc.Format) + " is not shared");
    ComPtr<IDirect3DTexture9> texture;
    HANDLE handle = nullptr;
    d3d9::Check(device_->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT, &texture, &handle),
                "CreateTexture (a shared picture)");
    ComPtr<ID3D11Texture2D> from;
    d3d11::Check(device11_->OpenSharedResource(handle, IID_PPV_ARGS(&from)), "OpenSharedResource (a picture of Direct3D 9)");
    // Microsoft's list of what can be opened leaves this format out, though it opens here.
    D3D11_TEXTURE2D_DESC opened;
    from->GetDesc(&opened);
    if (opened.Format != DXGI_FORMAT_B8G8R8A8_UNORM || opened.Width != desc.Width || opened.Height != desc.Height || !(opened.BindFlags & D3D11_BIND_SHADER_RESOURCE))
        throw std::runtime_error("Direct3D 11 opens a shared picture as another one, of DXGI_FORMAT " + std::to_string(opened.Format));
    d3d9::Check(texture->GetSurfaceLevel(0, &both.to), "GetSurfaceLevel (a shared picture)");
    both.from = std::move(from);
    both.width = desc.Width, both.height = desc.Height;
}

void SharedD3D9::Carry(IDirect3DSurface9* const* pictures) {
    Turn& to = turns_[next_];
    Turn& from = turns_[(next_ + turns_.size() - 1) % turns_.size()];
    Turn& before = turns_[(next_ + turns_.size() - 2) % turns_.size()];
    next_ = (next_ + 1) % turns_.size();

    // It came out with the last call, and has been read by now for all that is asked of the card.
    if (before.reading) context11_->End(before.read.Get());
    if (std::exchange(to.reading, false))
        d3d11::Check(Await([&] { return context11_->GetData(to.read.Get(), nullptr, 0, 0); }), "GetData (a shared picture)");
    for (std::size_t i = 0; i < came_.size(); ++i) {
        Both& both = to.pictures[i];
        both.filled = false;
        if (!pictures[i]) continue;
        D3DSURFACE_DESC desc;
        d3d9::Check(pictures[i]->GetDesc(&desc), "GetDesc (a picture to share)");
        Fit(both, desc);
        d3d9::Check(device_->StretchRect(pictures[i], nullptr, both.to.Get(), nullptr, D3DTEXF_NONE), "StretchRect (a picture to share)");
        both.filled = true;
    }
    d3d9::Check(to.drawn->Issue(D3DISSUE_END), "Issue (a shared picture)");
    // Sends it to the card now. Without that it is not begun until the game has more to draw.
    d3d9::Check(to.drawn->GetData(nullptr, 0, D3DGETDATA_FLUSH), "GetData (a shared picture)");
    to.drawing = true;

    const bool came = std::exchange(from.drawing, false);
    if (came) {
        d3d9::Check(Await([&] { return from.drawn->GetData(nullptr, 0, D3DGETDATA_FLUSH); }), "GetData (a shared picture)");
        from.reading = true;
    }
    for (std::size_t i = 0; i < came_.size(); ++i) came_[i] = came && from.pictures[i].filled ? from.pictures[i].from.Get() : nullptr;
}

}  // namespace uht::stereo
