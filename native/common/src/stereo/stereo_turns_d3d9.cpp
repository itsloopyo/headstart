// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_turns_d3d9.h"

#include <MinHook.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

#include "d3d9_check.h"

namespace uht::stereo {
namespace {

using d3d9::Check;
using Microsoft::WRL::ComPtr;

// IDirect3DDevice9's, counted from IUnknown's QueryInterface.
constexpr std::size_t kSetTargetSlot = 37, kSetStateSlot = 57;

using SetTargetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using SetStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
SetTargetFn g_setTarget = nullptr;
SetStateFn g_setState = nullptr;
TurnsD3D9* g_turns = nullptr;

// Both go back to all of the picture whenever the first render target is set.
class KeptRects {
public:
    explicit KeptRects(IDirect3DDevice9* device) : device_(device) {
        Check(device->GetViewport(&viewport_), "GetViewport");
        Check(device->GetScissorRect(&scissor_), "GetScissorRect");
    }
    ~KeptRects() {
        device_->SetViewport(&viewport_);
        device_->SetScissorRect(&scissor_);
    }
    KeptRects(const KeptRects&) = delete;
    KeptRects& operator=(const KeptRects&) = delete;

private:
    IDirect3DDevice9* device_;
    D3DVIEWPORT9 viewport_{};
    RECT scissor_{};
};

}  // namespace

TurnsD3D9::TurnsD3D9() {
    if (g_turns) throw std::logic_error("a second TurnsD3D9");
    g_turns = this;
}

TurnsD3D9::~TurnsD3D9() {
    Unhook();
    for (void* const h : hooks_) MH_RemoveHook(h);
    g_turns = nullptr;
}

void TurnsD3D9::Match(IDirect3DDevice9* device) {
    if (device_ != device) LetGo();
    ComPtr<IDirect3DSurface9> screen;
    Check(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen), "GetBackBuffer");
    D3DSURFACE_DESC desc;
    Check(screen->GetDesc(&desc), "GetDesc (the screen)");
    device_ = device;
    screen_ = screen.Get();
    const bool same = layer_ && desc.Width == desc_.Width && desc.Height == desc_.Height && desc.Format == desc_.Format &&
                      desc.MultiSampleType == desc_.MultiSampleType && desc.MultiSampleQuality == desc_.MultiSampleQuality;
    if (same) return;
    eyes_.Reset(), whole_.Reset(), layer_.Reset(), hud_.Reset(), magnified_.Reset(), smaller_.clear(), reticle_.Reset(), middle_.Reset();
    eyeWidth_ = eyeHeight_ = 0;
    const bool sampled = desc.MultiSampleType != D3DMULTISAMPLE_NONE;
    const auto make = [&](UINT width, D3DFORMAT format, bool asScreen, ComPtr<IDirect3DSurface9>& to, const char* what) {
        Check(device->CreateRenderTarget(width, desc.Height, format, asScreen ? desc.MultiSampleType : D3DMULTISAMPLE_NONE,
                                         asScreen ? desc.MultiSampleQuality : 0, FALSE, &to, nullptr),
              what);
    };
    // The layer is drawn into with the game's own depth buffer bound, which has to have as many samples.
    make(desc.Width, D3DFMT_A8R8G8B8, true, layer_, "CreateRenderTarget (the HUD's layer)");
    if (sampled) {
        make(desc.Width, desc.Format, false, whole_, "CreateRenderTarget (an eye)");
        make(desc.Width, D3DFMT_A8R8G8B8, false, hud_, "CreateRenderTarget (the HUD)");
    }
    desc_ = desc;
}

void TurnsD3D9::MakeEyes(UINT width, UINT height) {
    if (eyes_ && width == eyeWidth_ && height == eyeHeight_) return;
    eyes_.Reset();
    eyeWidth_ = eyeHeight_ = 0;
    Check(device_->CreateRenderTarget(width * 2, height, desc_.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &eyes_, nullptr), "CreateRenderTarget (the eyes)");
    eyeWidth_ = width, eyeHeight_ = height;
}

// What the last frame left is done with. False on a lost device.
bool TurnsD3D9::Afresh(IDirect3DDevice9* device) {
    taken_ = 0;
    begun_ = false;
    if (d3d9::Lost(device)) return false;
    Lift();
    hudOn_ = false;
    Match(device);
    return true;
}

void TurnsD3D9::MagnifiedBegins(IDirect3DDevice9* device) {
    magnifiedDone_ = false;
    Afresh(device);
}

void TurnsD3D9::MagnifiedDone(IDirect3DDevice9* device, UINT size) {
    if (device != device_ || d3d9::Lost(device)) return;
    if (!magnified_ || magnifiedSize_ != size) MakeMagnified(size);
    IDirect3DSurface9* from = Resolved();
    const auto on = [&](IDirect3DSurface9* to) {
        Check(device->StretchRect(from, nullptr, to, nullptr, D3DTEXF_LINEAR), "StretchRect (a scope's picture)");
        from = to;
    };
    for (const auto& s : smaller_) on(s.Get());
    on(magnified_.Get());
    magnifiedDone_ = true;
}

// StretchRect reads four pixels for one, so a picture that is to be less than half as large gets there in steps.
void TurnsD3D9::MakeMagnified(UINT size) {
    magnified_.Reset();
    smaller_.clear();
    const auto make = [&](UINT width, UINT height, ComPtr<IDirect3DSurface9>& to) {
        Check(device_->CreateRenderTarget(width, height, desc_.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &to, nullptr), "CreateRenderTarget (a scope's picture)");
    };
    const auto half = [&](UINT from) { return from > size ? std::max(size, (from + 1) / 2) : from; };
    for (UINT w = desc_.Width, h = desc_.Height; w > 2 * size || h > 2 * size;) make(w = half(w), h = half(h), smaller_.emplace_back());
    make(size, size, magnified_);
    magnifiedSize_ = size;
}

void TurnsD3D9::LeftBegins(IDirect3DDevice9* device, UINT width, UINT height) {
    if (!Afresh(device)) return;
    if (width == desc_.Width && height == desc_.Height) return;
    Hook();
    if (!larger_.Begin(device, screen_, width, height, g_setTarget)) return;
    try {
        MakeEyes(width, height);
        begun_ = true;
    } catch (const std::exception& e) {
        if (d3d9::Lost(device)) larger_.End(false);
        else larger_.CannotBe(e.what());
    }
}

// The back buffer's scene, with one sample to a pixel.
IDirect3DSurface9* TurnsD3D9::Resolved() {
    if (!whole_) return screen_;
    // Direct3D 9 resolves a multisampled picture into one of its own size only.
    Check(device_->StretchRect(screen_, nullptr, whole_.Get(), nullptr, D3DTEXF_NONE), "StretchRect (the scene, resolved)");
    return whole_.Get();
}

void TurnsD3D9::CopyTo(int eye) {
    IDirect3DSurface9* const from = larger_.In() ? larger_.Picture() : Resolved();
    const LONG width = static_cast<LONG>(eyeWidth_);
    const RECT to{eye * width, 0, (eye + 1) * width, static_cast<LONG>(eyeHeight_)};
    // A larger scene that was given up on half way is in the back buffer.
    const bool stretched = !larger_.In() && (eyeWidth_ != desc_.Width || eyeHeight_ != desc_.Height);
    Check(device_->StretchRect(from, nullptr, eyes_.Get(), &to, stretched ? D3DTEXF_LINEAR : D3DTEXF_NONE), "StretchRect (an eye's scene)");
}

void TurnsD3D9::LeftDone(IDirect3DDevice9* device) {
    taken_ = 0;
    const bool begun = std::exchange(begun_, false) && device == device_;
    if (d3d9::Lost(device)) return;
    if (!begun) {
        Lift();
        hudOn_ = false;
        Match(device);
        MakeEyes(desc_.Width, desc_.Height);
    }
    CopyTo(0);
    taken_ = 1;
}

void TurnsD3D9::RightDone(IDirect3DDevice9* device) {
    if (std::exchange(taken_, 0) != 1 || device != device_ || d3d9::Lost(device)) return;
    CopyTo(1);
    larger_.End(true);
    Check(device->ColorFill(layer_.Get(), nullptr, 0), "ColorFill (the HUD's layer)");
    Hook();
    taken_ = 2;
    hudOn_ = true;
    reticleDrawn_ = false;
    ComPtr<IDirect3DSurface9> bound;
    Check(device->GetRenderTarget(0, &bound), "GetRenderTarget");
    if (bound.Get() != screen_) return;
    const KeptRects rects(device);
    Lay();
}

void TurnsD3D9::ReticleBegins(IDirect3DDevice9* device) {
    if (!laid_ || onReticle_ || device != device_ || d3d9::Lost(device)) return;
    if (!reticle_) {
        const auto side = static_cast<UINT>(std::lround(desc_.Height * kReticlePart / 2)) * 2;
        ComPtr<IDirect3DSurface9> all, middle;
        Check(device->CreateRenderTarget(desc_.Width, desc_.Height, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &all, nullptr), "CreateRenderTarget (the reticle)");
        Check(device->CreateRenderTarget(side, side, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &middle, nullptr), "CreateRenderTarget (the reticle's middle)");
        reticle_ = std::move(all), middle_ = std::move(middle);
    }
    if (!std::exchange(reticleDrawn_, true)) Check(device->ColorFill(reticle_.Get(), nullptr, 0), "ColorFill (the reticle)");
    const KeptRects rects(device);
    device->GetDepthStencilSurface(&depth_);
    // It may have other samples than this picture.
    if (depth_) Check(device->SetDepthStencilSurface(nullptr), "SetDepthStencilSurface (none)");
    onReticle_ = true;
    Check(g_setTarget(device, 0, reticle_.Get()), "SetRenderTarget (the reticle)");
}

void TurnsD3D9::ReticleDone(IDirect3DDevice9* device) {
    if (device != device_ || !std::exchange(onReticle_, false)) return;
    const Microsoft::WRL::ComPtr<IDirect3DSurface9> depth = std::exchange(depth_, nullptr);
    if (laid_) {
        const KeptRects rects(device);
        Check(g_setTarget(device, 0, layer_.Get()), "SetRenderTarget (the HUD's layer)");
    }
    if (depth) Check(device->SetDepthStencilSurface(depth.Get()), "SetDepthStencilSurface (the game's)");
}

IDirect3DSurface9* TurnsD3D9::Reticle() {
    if (!std::exchange(reticleDrawn_, false)) return nullptr;
    D3DSURFACE_DESC middle;
    Check(middle_->GetDesc(&middle), "GetDesc (the reticle's middle)");
    const LONG left = (static_cast<LONG>(desc_.Width) - static_cast<LONG>(middle.Width)) / 2, top = (static_cast<LONG>(desc_.Height) - static_cast<LONG>(middle.Height)) / 2;
    const RECT from{left, top, left + static_cast<LONG>(middle.Width), top + static_cast<LONG>(middle.Height)};
    Check(device_->StretchRect(reticle_.Get(), &from, middle_.Get(), nullptr, D3DTEXF_NONE), "StretchRect (the reticle)");
    return middle_.Get();
}

void TurnsD3D9::Lay() {
    Check(g_setTarget(device_, 0, layer_.Get()), "SetRenderTarget (the HUD's layer)");
    for (std::size_t i = 0; i < Blend9::kStates; ++i) Check(device_->GetRenderState(Blend9::kTypes[i], &theirs_.v[i]), "GetRenderState");
    laid_ = true;
    Blend(theirs_.ForLayer());
}

// The engine takes its back buffer to be bound still.
void TurnsD3D9::Lift() {
    larger_.End(false);
    if (onReticle_) ReticleDone(device_);
    if (!std::exchange(laid_, false)) return;
    Blend(theirs_);
    const KeptRects rects(device_);
    Check(g_setTarget(device_, 0, screen_), "SetRenderTarget (the screen)");
}

void TurnsD3D9::Blend(const Blend9& blend) {
    for (std::size_t i = 0; i < Blend9::kStates; ++i) g_setState(device_, Blend9::kTypes[i], blend.v[i]);
}

std::optional<TurnsD3D9::Pictures> TurnsD3D9::Presenting(IDirect3DDevice9* device) {
    const bool whole = std::exchange(taken_, 0) == 2 && device == device_, magnified = std::exchange(magnifiedDone_, false);
    hudOn_ = false;
    if (device != device_) return std::nullopt;
    // A frame that the game has left half way is shown as far as it came.
    if (larger_.In() && !d3d9::Lost(device)) larger_.End(true);
    Lift();
    if (!whole || d3d9::Lost(device)) return std::nullopt;
    if (hud_) Check(device->StretchRect(layer_.Get(), nullptr, hud_.Get(), nullptr, D3DTEXF_NONE), "StretchRect (the HUD, resolved)");
    return Pictures{eyes_.Get(), hud_ ? hud_.Get() : layer_.Get(), magnified ? magnified_.Get() : nullptr, Reticle()};
}

void TurnsD3D9::ShowLeft(const RECT& seen) {
    const auto across = [&](LONG x) { return std::lround(static_cast<double>(x) * eyeWidth_ / desc_.Width); };
    const auto down = [&](LONG y) { return std::lround(static_cast<double>(y) * eyeHeight_ / desc_.Height); };
    const RECT part{across(seen.left), down(seen.top), across(seen.right), down(seen.bottom)};
    if (!whole_) return Check(device_->StretchRect(eyes_.Get(), &part, screen_, nullptr, D3DTEXF_LINEAR), "StretchRect (the left eye on the screen)");
    Check(device_->StretchRect(eyes_.Get(), &part, whole_.Get(), nullptr, D3DTEXF_LINEAR), "StretchRect (the left eye, the screen's size)");
    Check(device_->StretchRect(whole_.Get(), nullptr, screen_, nullptr, D3DTEXF_NONE), "StretchRect (the left eye on the screen)");
}

void TurnsD3D9::LetGo() {
    taken_ = 0;
    hudOn_ = begun_ = magnifiedDone_ = false;
    reticleDrawn_ = false;
    larger_.LetGo();
    if (std::exchange(laid_, false)) {
        // A lost device may refuse this and is reset all the same.
        Blend(theirs_);
        g_setTarget(device_, 0, screen_);
    }
    if (std::exchange(onReticle_, false) && depth_) device_->SetDepthStencilSurface(depth_.Get());
    depth_.Reset();
    Unhook();
    eyes_.Reset(), whole_.Reset(), layer_.Reset(), hud_.Reset(), magnified_.Reset(), smaller_.clear(), reticle_.Reset(), middle_.Reset();
    eyeWidth_ = eyeHeight_ = 0;
    device_ = nullptr;
    screen_ = nullptr;
}

HRESULT STDMETHODCALLTYPE TurnsD3D9::OnSetTarget(IDirect3DDevice9* device, DWORD index, IDirect3DSurface9* target) {
    TurnsD3D9* const t = g_turns;
    if (t && device == t->device_ && t->larger_.In()) return t->larger_.SetTarget(index, target);
    if (!t || device != t->device_ || !t->hudOn_ || index != 0 || !target) return g_setTarget(device, index, target);
    const bool layer = target == t->screen_ || target == t->Onto();
    if (!layer && std::exchange(t->laid_, false)) t->Blend(t->theirs_);
    const bool lay = layer && !t->laid_;
    const HRESULT set = g_setTarget(device, 0, layer ? t->Onto() : target);
    if (!lay || FAILED(set)) return set;
    for (std::size_t i = 0; i < Blend9::kStates; ++i)
        if (const HRESULT got = device->GetRenderState(Blend9::kTypes[i], &t->theirs_.v[i]); FAILED(got)) return got;
    t->laid_ = true;
    t->Blend(t->theirs_.ForLayer());
    return set;
}

HRESULT STDMETHODCALLTYPE TurnsD3D9::OnSetState(IDirect3DDevice9* device, D3DRENDERSTATETYPE state, DWORD value) {
    TurnsD3D9* const t = g_turns;
    if (!t || !t->laid_ || device != t->device_) return g_setState(device, state, value);
    const auto at = std::ranges::find(Blend9::kTypes, state);
    if (at == Blend9::kTypes.end()) return g_setState(device, state, value);
    const Blend9 before = t->theirs_.ForLayer();
    t->theirs_.v[static_cast<std::size_t>(at - Blend9::kTypes.begin())] = value;
    const Blend9 now = t->theirs_.ForLayer();
    for (std::size_t i = 0; i < Blend9::kStates; ++i)
        if (now.v[i] != before.v[i])
            if (const HRESULT set = g_setState(device, Blend9::kTypes[i], now.v[i]); FAILED(set)) return set;
    return D3D_OK;
}

void TurnsD3D9::Hook() {
    if (hooked_) return;
    if (hooks_.empty()) {
        void** const vtable = *reinterpret_cast<void***>(device_);
        const auto hook = [&](std::size_t slot, auto* ours, auto& theirs, const char* name) {
            if (MH_CreateHook(vtable[slot], reinterpret_cast<void*>(ours), reinterpret_cast<void**>(&theirs)) != MH_OK)
                throw std::runtime_error(std::string("3D: ") + name + " could not be hooked");
            hooks_.push_back(vtable[slot]);
        };
        hook(kSetTargetSlot, &OnSetTarget, g_setTarget, "SetRenderTarget");
        hook(kSetStateSlot, &OnSetState, g_setState, "SetRenderState");
    }
    for (void* const h : hooks_)
        if (MH_QueueEnableHook(h) != MH_OK) throw std::runtime_error("3D: the hooks on the Direct3D 9 device could not be put in");
    if (MH_ApplyQueued() != MH_OK) throw std::runtime_error("3D: the hooks on the Direct3D 9 device could not be put in");
    hooked_ = true;
}

void TurnsD3D9::Unhook() {
    if (!std::exchange(hooked_, false)) return;
    for (void* const h : hooks_) MH_QueueDisableHook(h);
    MH_ApplyQueued();
}

}  // namespace uht::stereo
