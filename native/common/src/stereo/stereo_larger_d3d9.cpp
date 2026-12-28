// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_larger_d3d9.h"

#include <MinHook.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "d3d9_check.h"

namespace uht::stereo {
namespace {

namespace log = cameraunlock::logging;
using d3d9::Check;
using Microsoft::WRL::ComPtr;

using SetDepthFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*);
using SetViewportFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
using GetViewportFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DVIEWPORT9*);
using SetScissorFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*);
using GetScissorFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, RECT*);
using ClearFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
using StretchFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);

SetDepthFn g_setDepth = nullptr;
SetViewportFn g_setViewport = nullptr;
GetViewportFn g_getViewport = nullptr;
SetScissorFn g_setScissor = nullptr;
GetScissorFn g_getScissor = nullptr;
ClearFn g_clear = nullptr;
StretchFn g_stretch = nullptr;
LargerD3D9::SetTargetFn g_setTarget = nullptr;
LargerD3D9* g_larger = nullptr;

LONG Scaled(LONG at, UINT ours, UINT theirs) { return std::lround(static_cast<double>(at) * ours / theirs); }

// What the game's shaders can read, unlike a plain depth buffer.
bool IsTexture(IDirect3DSurface9* surface) {
    ComPtr<IDirect3DBaseTexture9> texture;
    return SUCCEEDED(surface->GetContainer(__uuidof(IDirect3DBaseTexture9), reinterpret_cast<void**>(texture.GetAddressOf()))) && texture;
}

// A frame or two can begin with something else bound, as after a load.
constexpr int kMostUnbound = 60;

bool HasStencil(D3DFORMAT f) { return f == D3DFMT_D24S8 || f == D3DFMT_D24FS8 || f == D3DFMT_D24X4S4 || f == D3DFMT_D15S1; }

std::string Size(UINT width, UINT height) { return std::to_string(width) + " x " + std::to_string(height); }

}  // namespace

struct LargerD3D9::Hooks {
    static LargerD3D9* Of(IDirect3DDevice9* device) { return g_larger && g_larger->in_ && device == g_larger->device_ ? g_larger : nullptr; }

    static HRESULT STDMETHODCALLTYPE SetDepth(IDirect3DDevice9* device, IDirect3DSurface9* depth) {
        LargerD3D9* const l = Of(device);
        if (!l || !depth) return g_setDepth(device, depth);
        const bool ours = depth == l->depth_.Get();
        // The game can put back what it was told is bound.
        if (!l->bound_) return g_setDepth(device, ours ? l->theirDepth_ : depth);
        if (ours || depth == l->theirDepth_) return g_setDepth(device, l->depth_.Get());
        l->GiveUp("the game draws its scene with a second depth buffer");
        return g_setDepth(device, depth);
    }
    static HRESULT STDMETHODCALLTYPE SetViewport(IDirect3DDevice9* device, const D3DVIEWPORT9* viewport) {
        LargerD3D9* const l = Of(device);
        return l && l->bound_ && viewport ? l->PutViewport(*viewport) : g_setViewport(device, viewport);
    }
    static HRESULT STDMETHODCALLTYPE GetViewport(IDirect3DDevice9* device, D3DVIEWPORT9* viewport) {
        LargerD3D9* const l = Of(device);
        if (!l || !l->bound_ || !viewport) return g_getViewport(device, viewport);
        *viewport = l->viewport_;
        return D3D_OK;
    }
    static HRESULT STDMETHODCALLTYPE SetScissor(IDirect3DDevice9* device, const RECT* scissor) {
        LargerD3D9* const l = Of(device);
        return l && l->bound_ && scissor ? l->PutScissor(*scissor) : g_setScissor(device, scissor);
    }
    static HRESULT STDMETHODCALLTYPE GetScissor(IDirect3DDevice9* device, RECT* scissor) {
        LargerD3D9* const l = Of(device);
        if (!l || !l->bound_ || !scissor) return g_getScissor(device, scissor);
        *scissor = l->scissor_;
        return D3D_OK;
    }
    static HRESULT STDMETHODCALLTYPE Clear(IDirect3DDevice9* device, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
        LargerD3D9* const l = Of(device);
        if (!l || !l->bound_ || !count || !rects) return g_clear(device, count, rects, flags, color, z, stencil);
        std::vector<D3DRECT> ours(count);
        std::transform(rects, rects + count, ours.begin(), [&](const D3DRECT& r) {
            const RECT o = l->Ours(RECT{r.x1, r.y1, r.x2, r.y2});
            return D3DRECT{o.left, o.top, o.right, o.bottom};
        });
        return g_clear(device, count, ours.data(), flags, color, z, stencil);
    }
    static HRESULT STDMETHODCALLTYPE Stretch(IDirect3DDevice9* device, IDirect3DSurface9* from, const RECT* part, IDirect3DSurface9* to, const RECT* there,
                                             D3DTEXTUREFILTERTYPE filter) {
        LargerD3D9* const l = Of(device);
        if (!l || !from || !to) return g_stretch(device, from, part, to, there, filter);
        if (from == l->theirDepth_ || from == l->depth_.Get()) {
            l->GiveUp("the game copies its depth buffer");
            return g_stretch(device, l->theirDepth_, part, to, there, filter);
        }
        const auto isOurs = [&](IDirect3DSurface9* s) { return s == l->screen_ || s == l->color_.Get(); };
        const bool out = isOurs(from), in = isOurs(to);
        if (!out && !in) return g_stretch(device, from, part, to, there, filter);
        RECT source{}, target{};
        if (out && part) source = l->Ours(*part), part = &source;
        if (in && there) target = l->Ours(*there), there = &target;
        if (in) return l->CopyIn(from, part, there);
        if (const HRESULT resolved = l->Resolve(); FAILED(resolved)) return resolved;
        return g_stretch(device, l->whole_ ? l->whole_.Get() : l->color_.Get(), part, to, there, D3DTEXF_LINEAR);
    }
};

LargerD3D9::LargerD3D9() {
    if (g_larger) throw std::logic_error("a second LargerD3D9");
    g_larger = this;
}

LargerD3D9::~LargerD3D9() {
    Unhook();
    for (void* const h : hooks_) MH_RemoveHook(h);
    g_larger = nullptr;
}

void LargerD3D9::Free() { color_.Reset(), depth_.Reset(), whole_.Reset(), window_.Reset(); }

void LargerD3D9::CannotBe(const std::string& why) {
    End(false);
    Free();
    Refuse(why);
}

// Direct3D 9 resolves a multisampled picture into one of its own size only.
HRESULT LargerD3D9::Resolve() { return whole_ ? g_stretch(device_, color_.Get(), nullptr, whole_.Get(), nullptr, D3DTEXF_NONE) : D3D_OK; }

// And it does not stretch into a multisampled one.
HRESULT LargerD3D9::CopyIn(IDirect3DSurface9* from, const RECT* part, const RECT* there) {
    if (!whole_) return g_stretch(device_, from, part, color_.Get(), there, D3DTEXF_LINEAR);
    if (const HRESULT resolved = Resolve(); FAILED(resolved)) return resolved;
    if (const HRESULT copied = g_stretch(device_, from, part, whole_.Get(), there, D3DTEXF_LINEAR); FAILED(copied)) return copied;
    return g_stretch(device_, whole_.Get(), nullptr, color_.Get(), nullptr, D3DTEXF_NONE);
}

void LargerD3D9::Refuse(const std::string& why) {
    refused_ = true;
    if (std::ranges::find(said_, why) != said_.end()) return;
    said_.push_back(why);
    log::Line("vr: each eye is drawn at the size of the game's window and not the headset's: %s", why.c_str());
}

bool LargerD3D9::Make(IDirect3DDevice9* device, const D3DSURFACE_DESC& screen, UINT width, UINT height, IDirect3DSurface9* depth) {
    D3DSURFACE_DESC d;
    Check(depth->GetDesc(&d), "GetDesc (the game's depth buffer)");
    const bool same = color_ && device_ == device && width == width_ && height == height_ && screen.Width == screenDesc_.Width && screen.Height == screenDesc_.Height &&
                      screen.Format == screenDesc_.Format && screen.MultiSampleType == screenDesc_.MultiSampleType &&
                      screen.MultiSampleQuality == screenDesc_.MultiSampleQuality && d.Format == depthFormat_;
    if (same) return true;
    Free();
    if (IsTexture(depth)) {
        Refuse("the game's depth buffer is a texture");
        return false;
    }
    if (d.Width != screen.Width || d.Height != screen.Height || d.MultiSampleType != screen.MultiSampleType) {
        Refuse("the game's depth buffer is not the size of its picture");
        return false;
    }
    // The same samples as the game's own, so that its antialiasing stays what the player has chosen.
    Check(device->CreateRenderTarget(width, height, screen.Format, screen.MultiSampleType, screen.MultiSampleQuality, FALSE, &color_, nullptr),
          "CreateRenderTarget (a larger scene)");
    Check(device->CreateDepthStencilSurface(width, height, d.Format, screen.MultiSampleType, screen.MultiSampleQuality, FALSE, &depth_, nullptr),
          "CreateDepthStencilSurface (a larger scene)");
    if (screen.MultiSampleType != D3DMULTISAMPLE_NONE) {
        Check(device->CreateRenderTarget(width, height, screen.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &whole_, nullptr), "CreateRenderTarget (a larger scene, resolved)");
        Check(device->CreateRenderTarget(screen.Width, screen.Height, screen.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &window_, nullptr),
              "CreateRenderTarget (the scene, the window's size)");
    }
    screenDesc_ = screen, depthFormat_ = d.Format, width_ = width, height_ = height;
    log::Line("vr: each eye is drawn %s, with %s; the game's window is %s", Size(width, height).c_str(),
              whole_ ? (std::to_string(static_cast<int>(screen.MultiSampleType)) + "x antialiasing as in the game").c_str() : "no multisampling, as in the game",
              Size(screen.Width, screen.Height).c_str());
    said_.clear();  // or a refusal after this line would not be in the log
    return true;
}

bool LargerD3D9::Begin(IDirect3DDevice9* device, IDirect3DSurface9* screen, UINT width, UINT height, SetTargetFn setTarget) {
    if (refused_ || in_) return in_;
    ComPtr<IDirect3DSurface9> target, depth;
    Check(device->GetRenderTarget(0, &target), "GetRenderTarget");
    device->GetDepthStencilSurface(&depth);
    if (target.Get() != screen || !depth) {
        if (++unbound_ >= kMostUnbound) Refuse("the game begins its scene with its picture or its depth buffer not bound");
        return false;
    }
    unbound_ = 0;
    D3DSURFACE_DESC desc;
    Check(screen->GetDesc(&desc), "GetDesc (the screen)");
    try {
        if (!Make(device, desc, width, height, depth.Get())) return false;
        device_ = device, screen_ = screen, theirDepth_ = depth.Get();
        g_setTarget = setTarget;
        Hook();
    } catch (const std::exception& e) {
        Free();
        if (!d3d9::Lost(device)) Refuse(e.what());
        return false;
    }
    D3DVIEWPORT9 viewport;
    RECT scissor;
    Check(g_getViewport(device, &viewport), "GetViewport");
    Check(g_getScissor(device, &scissor), "GetScissorRect");
    in_ = true;
    HRESULT bound = BindOurs();
    if (SUCCEEDED(bound)) bound = PutViewport(viewport);
    if (SUCCEEDED(bound)) bound = PutScissor(scissor);
    if (SUCCEEDED(bound)) return true;
    End(false);
    if (!d3d9::Lost(device)) Refuse("Direct3D does not bind a larger picture");
    return false;
}

HRESULT LargerD3D9::BindOurs() {
    if (const HRESULT set = g_setTarget(device_, 0, color_.Get()); FAILED(set)) return set;
    // Direct3D sets both to all of the picture.
    viewport_ = {0, 0, screenDesc_.Width, screenDesc_.Height, 0, 1};
    scissor_ = {0, 0, static_cast<LONG>(screenDesc_.Width), static_cast<LONG>(screenDesc_.Height)};
    bound_ = true;
    ComPtr<IDirect3DSurface9> depth;
    device_->GetDepthStencilSurface(&depth);
    if (depth && depth.Get() == theirDepth_) return g_setDepth(device_, depth_.Get());
    return D3D_OK;
}

HRESULT LargerD3D9::SetTarget(DWORD index, IDirect3DSurface9* target) {
    if (index) {
        if (target) {
            D3DSURFACE_DESC desc;
            if (bound_) {
                GiveUp("the game draws its scene into two pictures at once");
            } else if (SUCCEEDED(target->GetDesc(&desc)) && desc.Width == screenDesc_.Width && desc.Height == screenDesc_.Height) {
                // A deferred renderer's: it draws the scene into those first, and then lights the screen from them, pixel by pixel.
                GiveUp("the game draws its scene into several pictures of its own first, the size of its screen");
            }
        }
        return g_setTarget(device_, index, target);
    }
    if (target && (target == screen_ || target == color_.Get())) return BindOurs();
    const HRESULT set = g_setTarget(device_, 0, target);
    if (FAILED(set) || !std::exchange(bound_, false)) return set;
    ComPtr<IDirect3DSurface9> depth;
    device_->GetDepthStencilSurface(&depth);
    if (depth && depth == depth_) g_setDepth(device_, theirDepth_);
    return set;
}

IDirect3DSurface9* LargerD3D9::Picture() {
    Check(Resolve(), "StretchRect (a larger scene, resolved)");
    return whole_ ? whole_.Get() : color_.Get();
}

void LargerD3D9::ToScreen() {
    IDirect3DSurface9* const picture = Picture();
    if (!window_) return Check(g_stretch(device_, picture, nullptr, screen_, nullptr, D3DTEXF_LINEAR), "StretchRect (a larger scene to the screen)");
    Check(g_stretch(device_, picture, nullptr, window_.Get(), nullptr, D3DTEXF_LINEAR), "StretchRect (a larger scene, the window's size)");
    Check(g_stretch(device_, window_.Get(), nullptr, screen_, nullptr, D3DTEXF_NONE), "StretchRect (the scene to the screen)");
}

void LargerD3D9::End(bool keep) {
    if (!std::exchange(in_, false)) return;
    if (std::exchange(bound_, false)) {
        g_setTarget(device_, 0, screen_);
        ComPtr<IDirect3DSurface9> depth;
        device_->GetDepthStencilSurface(&depth);
        if (depth && depth == depth_) g_setDepth(device_, theirDepth_);
        if (keep) ClearTheirDepth();
        g_setViewport(device_, &viewport_);
        g_setScissor(device_, &scissor_);
    }
    if (keep) ToScreen();
}

// The scene's depth is in ours, and what a HUD draws with a depth test is not to meet what an older frame left.
void LargerD3D9::ClearTheirDepth() {
    ComPtr<IDirect3DSurface9> depth;
    device_->GetDepthStencilSurface(&depth);
    if (!depth || depth.Get() != theirDepth_) return;
    const RECT all{0, 0, static_cast<LONG>(screenDesc_.Width), static_cast<LONG>(screenDesc_.Height)};
    g_setScissor(device_, &all);
    Check(g_clear(device_, 0, nullptr, D3DCLEAR_ZBUFFER | (HasStencil(depthFormat_) ? D3DCLEAR_STENCIL : 0), 0, 1, 0), "Clear (the game's depth buffer)");
}

void LargerD3D9::GiveUp(const std::string& why) {
    Refuse(why);
    try {
        End(true);
    } catch (const std::exception& e) {
        if (!d3d9::Lost(device_)) Refuse(e.what());
    }
    Free();
}

RECT LargerD3D9::Ours(const RECT& r) const {
    return {Scaled(r.left, width_, screenDesc_.Width), Scaled(r.top, height_, screenDesc_.Height), Scaled(r.right, width_, screenDesc_.Width),
            Scaled(r.bottom, height_, screenDesc_.Height)};
}

D3DVIEWPORT9 LargerD3D9::Ours(const D3DVIEWPORT9& v) const {
    const RECT r = Ours(RECT{static_cast<LONG>(v.X), static_cast<LONG>(v.Y), static_cast<LONG>(v.X + v.Width), static_cast<LONG>(v.Y + v.Height)});
    const auto across = static_cast<DWORD>(r.right - r.left), down = static_cast<DWORD>(r.bottom - r.top);
    return {static_cast<DWORD>(r.left), static_cast<DWORD>(r.top), std::max<DWORD>(across, 1), std::max<DWORD>(down, 1), v.MinZ, v.MaxZ};
}

HRESULT LargerD3D9::PutViewport(const D3DVIEWPORT9& theirs) {
    const D3DVIEWPORT9 ours = Ours(theirs);
    const HRESULT set = g_setViewport(device_, &ours);
    if (SUCCEEDED(set)) viewport_ = theirs;
    return set;
}

HRESULT LargerD3D9::PutScissor(const RECT& theirs) {
    const RECT ours = Ours(theirs);
    const HRESULT set = g_setScissor(device_, &ours);
    if (SUCCEEDED(set)) scissor_ = theirs;
    return set;
}

void LargerD3D9::LetGo() {
    End(false);
    Unhook();
    Free();
    refused_ = false;
    unbound_ = 0;
    device_ = nullptr;
    screen_ = theirDepth_ = nullptr;
}

void LargerD3D9::Hook() {
    if (hooked_) return;
    if (hooks_.empty()) {
        void** const vtable = *reinterpret_cast<void***>(device_);
        // Slots of IDirect3DDevice9, counted from IUnknown's QueryInterface.
        const auto hook = [&](std::size_t slot, auto* ours, auto& theirs, const char* name) {
            if (MH_CreateHook(vtable[slot], reinterpret_cast<void*>(ours), reinterpret_cast<void**>(&theirs)) != MH_OK) {
                for (void* const h : hooks_) MH_RemoveHook(h);
                hooks_.clear();
                throw std::runtime_error(std::string("Direct3D 9's ") + name + " could not be hooked");
            }
            hooks_.push_back(vtable[slot]);
        };
        hook(34, &Hooks::Stretch, g_stretch, "StretchRect");
        hook(39, &Hooks::SetDepth, g_setDepth, "SetDepthStencilSurface");
        hook(43, &Hooks::Clear, g_clear, "Clear");
        hook(47, &Hooks::SetViewport, g_setViewport, "SetViewport");
        hook(48, &Hooks::GetViewport, g_getViewport, "GetViewport");
        hook(75, &Hooks::SetScissor, g_setScissor, "SetScissorRect");
        hook(76, &Hooks::GetScissor, g_getScissor, "GetScissorRect");
    }
    hooked_ = true;
    for (void* const h : hooks_)
        if (MH_QueueEnableHook(h) != MH_OK) throw std::runtime_error("the hooks on the Direct3D 9 device could not be put in");
    if (MH_ApplyQueued() != MH_OK) throw std::runtime_error("the hooks on the Direct3D 9 device could not be put in");
}

void LargerD3D9::Unhook() {
    if (!std::exchange(hooked_, false)) return;
    for (void* const h : hooks_) MH_QueueDisableHook(h);
    MH_ApplyQueued();
}

}  // namespace uht::stereo
