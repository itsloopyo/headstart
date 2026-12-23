// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_split_d3d11.h"

#include <MinHook.h>
#include <cameraunlock/logging/file_log.h>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <utility>

#include "stereo_d3d11.h"

namespace uht::stereo {
namespace {

namespace log = cameraunlock::logging;
using Microsoft::WRL::ComPtr;

// ID3D11DeviceContext's, counted from IUnknown's QueryInterface.
constexpr std::size_t kSetTargetsSlot = 33, kClearSlot = 50;
// A picture the engine is done with is let go after this many frames that did not draw into it.
constexpr int kIdleFrames = 8;

using SetTargetsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
using ClearFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4]);
SetTargetsFn g_setTargets = nullptr;
ClearFn g_clear = nullptr;
SplitD3D11* g_split = nullptr;

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D: ") + what + " failed for the HUD's layer");
}

// The address of what a view is of. Nothing is read through it.
ID3D11Resource* ResourceOf(ID3D11View* view) {
    ComPtr<ID3D11Resource> r;
    view->GetResource(&r);
    return r.Get();
}

// Whether the left half of `eyes` can be copied to `screen` as it is.
bool Copies(ID3D11Texture2D* eyes, ID3D11Texture2D* screen) {
    D3D11_TEXTURE2D_DESC from, to;
    eyes->GetDesc(&from);
    screen->GetDesc(&to);
    return RawFormat(from.Format) == RawFormat(to.Format) && from.Width / 2 == to.Width && from.Height == to.Height;
}

ID3D11Resource* AsResource(ID3D11Texture2D* t) {
    ComPtr<ID3D11Resource> r;
    t->QueryInterface(IID_PPV_ARGS(&r));
    return r.Get();
}

}  // namespace

SplitD3D11::SplitD3D11() {
    if (g_split) throw std::logic_error("a second SplitD3D11");
    g_split = this;
}

SplitD3D11::~SplitD3D11() {
    Unhook();
    if (setTargets_) MH_RemoveHook(setTargets_);
    if (clear_) MH_RemoveHook(clear_);
    g_split = nullptr;
}

void SplitD3D11::Watch(ID3D11Texture2D* eyes) {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.emplace_back(eyes);
    ready_.store(false, std::memory_order_release);
}

void SplitD3D11::Unwatch() {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.clear();
    unwatch_ = true;
    ready_.store(false, std::memory_order_release);
}

// The view to use in place of `view`, which is `view` itself for everything but the back buffer of a
// frame whose scene is drawn.
ID3D11RenderTargetView* SplitD3D11::InPlaceOf(ID3D11RenderTargetView* view) {
    if (!view) return view;
    ID3D11Resource* const resource = ResourceOf(view);
    for (const Watched& w : watched_)
        if (w.resource == resource) {
            drawn_ = w.texture.Get();
            return view;
        }
    if (!drawn_ || resource != screen_) return view;
    if (!behind_) PutBehind(static_cast<ID3D11Texture2D*>(resource));
    D3D11_RENDER_TARGET_VIEW_DESC desc;
    view->GetDesc(&desc);
    return IsSrgb(desc.Format) ? srgb_.Get() : plain_.Get();
}

// A HUD that blurs what is behind it reads the back buffer, and finds the scene there as it does without 3D.
void SplitD3D11::PutBehind(ID3D11Texture2D* screen) {
    behind_ = true;
    D3D11_TEXTURE2D_DESC eyes;
    drawn_->GetDesc(&eyes);
    const D3D11_BOX left{0, 0, 0, eyes.Width / 2, eyes.Height, 1};
    if (Copies(drawn_, screen)) {
        context_->CopySubresourceRegion(screen, 0, 0, 0, 0, drawn_, 0, &left);
        return;
    }
    // A back buffer resized since the last Present, at the address of the one before. The frame will be flat.
    if (!behindBy_) return;
    ours_ = true;
    try {
        behindBy_->Take(CompositorD3D11::Layer::Left, drawn_, left);
        behindBy_->DrawBehind(screen, false);
    } catch (...) {
        // This is inside a call of the engine's, and Presenting is where it can be thrown.
        failed_ = std::current_exception();
    }
    ours_ = false;
}

void STDMETHODCALLTYPE SplitD3D11::OnSetTargets(ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* views,
                                                ID3D11DepthStencilView* depth) {
    SplitD3D11* const s = g_split;
    if (!s || s->ours_ || context != s->context_ || !views || count > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) {
        g_setTargets(context, count, views, depth);
        return;
    }
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> to{};
    for (UINT i = 0; i < count; ++i) to[i] = s->InPlaceOf(views[i]);
    g_setTargets(context, count, to.data(), depth);
}

void STDMETHODCALLTYPE SplitD3D11::OnClear(ID3D11DeviceContext* context, ID3D11RenderTargetView* view, const FLOAT color[4]) {
    SplitD3D11* const s = g_split;
    g_clear(context, s && !s->ours_ && context == s->context_ ? s->InPlaceOf(view) : view, color);
}

bool SplitD3D11::Switch(bool on) {
    // Both in one go, as MinHook stops every thread of the game for each.
    const auto queue = on ? &MH_QueueEnableHook : &MH_QueueDisableHook;
    return queue(setTargets_) == MH_OK && queue(clear_) == MH_OK && MH_ApplyQueued() == MH_OK;
}

void SplitD3D11::Hook(ID3D11DeviceContext* context) {
    void** const vtable = *reinterpret_cast<void***>(context);
    if (!setTargets_) {
        void* const set = vtable[kSetTargetsSlot];
        void* const clear = vtable[kClearSlot];
        if (MH_CreateHook(set, reinterpret_cast<void*>(&OnSetTargets), reinterpret_cast<void**>(&g_setTargets)) != MH_OK)
            throw std::runtime_error("3D: OMSetRenderTargets could not be hooked");
        if (MH_CreateHook(clear, reinterpret_cast<void*>(&OnClear), reinterpret_cast<void**>(&g_clear)) != MH_OK) {
            MH_RemoveHook(set);
            throw std::runtime_error("3D: ClearRenderTargetView could not be hooked");
        }
        setTargets_ = set;
        clear_ = clear;
    }
    if (!Switch(true)) {
        Switch(false);
        throw std::runtime_error("3D: the hooks on the immediate context could not be put in");
    }
    hooked_ = true;
}

void SplitD3D11::Unhook() {
    if (!hooked_) return;
    Switch(false);
    hooked_ = false;
}

void SplitD3D11::MatchLayer(ID3D11Device* device, ID3D11Texture2D* screen) {
    D3D11_TEXTURE2D_DESC desc;
    screen->GetDesc(&desc);
    if (desc.SampleDesc.Count > 1) throw std::runtime_error("3D: the game's back buffer is multisampled");
    // Throws for a format that is not handled, here and not in the hook that copies to the back buffer.
    RawFormat(desc.Format);
    if (layer_ && layerDesc_.Width == desc.Width && layerDesc_.Height == desc.Height) return;
    layer_.Reset();
    const CD3D11_TEXTURE2D_DESC layer(DXGI_FORMAT_R8G8B8A8_TYPELESS, desc.Width, desc.Height, 1, 1,
                                      D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    Check(device->CreateTexture2D(&layer, nullptr, &layer_), "CreateTexture2D");
    const CD3D11_RENDER_TARGET_VIEW_DESC plain(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM);
    const CD3D11_RENDER_TARGET_VIEW_DESC srgb(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    Check(device->CreateRenderTargetView(layer_.Get(), &plain, plain_.ReleaseAndGetAddressOf()), "CreateRenderTargetView");
    Check(device->CreateRenderTargetView(layer_.Get(), &srgb, srgb_.ReleaseAndGetAddressOf()), "CreateRenderTargetView (sRGB)");
    layerDesc_ = layer;
    constexpr FLOAT kNothing[4] = {0, 0, 0, 0};
    context_->ClearRenderTargetView(plain_.Get(), kNothing);
}

std::optional<SplitD3D11::Pictures> SplitD3D11::Presenting(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen) {
    ours_ = true;
    if (failed_) std::rethrow_exception(std::exchange(failed_, nullptr));
    std::optional<Pictures> frame;
    if (drawn_) frame = Pictures{drawn_, layer_.Get()};
    for (Watched& w : watched_) w.idle = w.texture.Get() == drawn_ ? 0 : w.idle + 1;
    std::erase_if(watched_, [&](const Watched& w) { return !w.wanted && w.idle > kIdleFrames; });

    {
        const std::lock_guard<std::mutex> hold(lock_);
        if (unwatch_ || !coming_.empty())
            for (Watched& w : watched_) w.wanted = false;
        unwatch_ = false;
        for (ComPtr<ID3D11Texture2D>& t : coming_) {
            ID3D11Resource* const resource = AsResource(t.Get());
            watched_.push_back({std::move(t), resource, true, 0});
        }
        coming_.clear();
    }
    if (watched_.empty()) {
        Unhook();
        // Each view keeps the layer as well.
        plain_.Reset(), srgb_.Reset(), layer_.Reset();
        behindBy_.reset();
        return frame;
    }
    context_ = context;
    // A swap chain that was just resized or made again had its HUD drawn into a back buffer this did
    // not know, so there is no layer for that frame.
    ID3D11Resource* const now = AsResource(screen);
    const ComPtr<ID3D11Texture2D> before = layer_;
    MatchLayer(device, screen);
    if (now != screen_ || before != layer_) frame.reset();
    screen_ = now;
    if (!behindBy_ && std::ranges::any_of(watched_, [&](const Watched& w) { return !Copies(w.texture.Get(), screen); }))
        behindBy_ = std::make_unique<CompositorD3D11>(device, context);
    if (!hooked_) Hook(context);
    const std::lock_guard<std::mutex> hold(lock_);
    if (coming_.empty() && !unwatch_ && watched_.back().wanted) ready_.store(true, std::memory_order_release);
    return frame;
}

void SplitD3D11::Presented() {
    if (drawn_ && layer_) {
        constexpr FLOAT kNothing[4] = {0, 0, 0, 0};
        context_->ClearRenderTargetView(plain_.Get(), kNothing);
    }
    drawn_ = nullptr;
    behind_ = false;
    ours_ = false;
}

}  // namespace uht::stereo
