// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_presenter_d3d9.h"

#include <string>

#include <cameraunlock/logging/file_log.h>

#include "d3d9_check.h"
#include "d3d9_reset.h"

namespace uht::stereo {
namespace {

namespace log = ::cameraunlock::logging;
using d3d9::Check;
using Microsoft::WRL::ComPtr;

PresenterD3D9* g_presenter = nullptr;

// PresenterD3D9::Step as bits of taken_.
constexpr int kTookLeft = 1, kTookHud = 2, kTookRight = 4;

// Of any of the game's devices. It draws with one, and what is let go of for another comes back with the next Present.
void BeforeReset(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*) {
    if (g_presenter) g_presenter->LetGo();
}

ComPtr<IDirect3DSurface9> Bound(IDirect3DDevice9* device) {
    ComPtr<IDirect3DSurface9> target;
    Check(device->GetRenderTarget(0, &target), "GetRenderTarget");
    return target;
}

// Clear stops at the viewport and the scissor, which may be a part of the picture.
void ClearAll(IDirect3DDevice9* device, IDirect3DSurface9* target, D3DCOLOR colour) {
    D3DVIEWPORT9 viewport;
    RECT scissor;
    Check(device->GetViewport(&viewport), "GetViewport");
    Check(device->GetScissorRect(&scissor), "GetScissorRect");
    // Both are set to all of it.
    Check(device->SetRenderTarget(0, target), "SetRenderTarget");
    Check(device->Clear(0, nullptr, D3DCLEAR_TARGET, colour, 1, 0), "Clear");
    device->SetViewport(&viewport);
    device->SetScissorRect(&scissor);
}

}  // namespace

PresenterD3D9::~PresenterD3D9() {
    if (g_presenter == this) g_presenter = nullptr;
}

void PresenterD3D9::Use(IDirect3DDevice9* device) {
    if (compositor_ && compositor_->Device() == device) return;
    compositor_.reset();
    bridge_.reset();
    pointer_.Forget();
    g_presenter = this;
    d3d9_reset::Listen(device, &BeforeReset);
    compositor_ = std::make_unique<CompositorD3D9>(device);
}

void PresenterD3D9::Took(Step step, int slot) {
    if (!compositor_ || !Failure().empty()) return;
    try {
        const int bit = 1 << static_cast<int>(step), others = (kTookLeft | kTookHud) & ~bit;
        if (slot_ != slot || taken_ != others) {
            taken_ = 0;
            // The frame's earlier steps were for a frame that has been shown since.
            if (step == Step::Right) return;
            slot_ = slot;
        }
        const ComPtr<IDirect3DSurface9> target = Bound(compositor_->Device());
        switch (step) {
            case Step::Left:
                compositor_->Take(CompositorD3D9::Layer::Left, target.Get());
                ClearAll(compositor_->Device(), target.Get(), D3DCOLOR_ARGB(0, 0, 0, 0));
                break;
            case Step::Hud:
                d3d9::RefuseWithoutAlpha(target.Get());
                compositor_->Take(CompositorD3D9::Layer::Hud, target.Get());
                ClearAll(compositor_->Device(), target.Get(), D3DCOLOR_ARGB(255, 0, 0, 0));
                break;
            case Step::Right: compositor_->Take(CompositorD3D9::Layer::Right, target.Get()); break;
        }
        taken_ |= bit;
    } catch (const std::exception& e) {
        taken_ = 0;
        if (!d3d9::Lost(compositor_->Device())) Fail(e.what());
    }
}

void PresenterD3D9::TookAll(IDirect3DDevice9* device, IDirect3DSurface9* eyes, IDirect3DSurface9* hud, int slot, bool leftOnly) {
    if (!Failure().empty()) return;
    try {
        Use(device);
        taken_ = 0;
        slot_ = slot;
        D3DSURFACE_DESC desc;
        Check(eyes->GetDesc(&desc), "GetDesc (both eyes)");
        const LONG width = static_cast<LONG>(desc.Width), height = static_cast<LONG>(desc.Height);
        const RECT left{0, 0, width / 2, height}, right{width / 2, 0, width, height};
        compositor_->Take(CompositorD3D9::Layer::Left, eyes, &left);
        compositor_->Take(CompositorD3D9::Layer::Right, eyes, leftOnly ? &left : &right);
        compositor_->Take(CompositorD3D9::Layer::Hud, hud);
        taken_ = kTookLeft | kTookHud | kTookRight;
    } catch (const std::exception& e) {
        taken_ = 0;
        if (!d3d9::Lost(device)) Fail(e.what());
    }
}

void PresenterD3D9::LetGo() {
    taken_ = 0;
    // A frame planned before the next Present would find nothing to take its pictures.
    Unpresented();
    window_.Close();
    share_.reset();
    bridge_.reset();
    compositor_.reset();
    pointer_.Forget();
    KeepPointerOff(false);
    KeepPointerIn(false);
}

bool PresenterD3D9::Present(IDirect3DDevice9* device, const view::Mark& mark, const std::optional<SIZE>& used) {
    const bool whole = taken_ == (kTookLeft | kTookHud | kTookRight);
    taken_ = 0;
    Presented();
    if (!Failure().empty() || (!whole && !Now().On())) {
        // A window of ours would stay over the game's, and the mouse pointer hidden.
        LetGo();
        return false;
    }
    if (d3d9::Lost(device)) return false;
    try {
        Use(device);
        const Frame frame = whole ? Planned(slot_) : Frame{Now()};
        const Packing packing = WindowPacking(frame.settings);
        const bool split = SplitsPicture(packing), headset = frame.settings.headset;
        const bool window = frame.settings.enabled && frame.settings.output == Output::FullSideBySide;
        if (!window) window_.Close();
        if (share_ && !headset) share_->None();
        if (!window && !headset) bridge_.reset();
        KeepPointerOff(split || window);
        KeepPointerIn(window);
        if (!whole && !split && !window && !headset) return false;
        ComPtr<IDirect3DSurface9> screen;
        Check(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen), "GetBackBuffer");
        D3DSURFACE_DESC desc;
        Check(screen->GetDesc(&desc), "GetDesc (the screen)");
        const SIZE size = used.value_or(SIZE{static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)});
        const RECT part{0, 0, size.cx, size.cy};
        const int width = static_cast<int>(size.cx), height = static_cast<int>(size.cy);
        CompositorD3D9& c = *compositor_;
        ShaderConstants k = Constants(frame, whole, width, height, mark);
        if (split || window || headset) pointer_.Place(k.pointer, PointerOver(), [&](const PointerImage& i) { c.SetPointer(i.bgra.data(), i.width, i.height); });
        if (!whole) {
            c.Take(CompositorD3D9::Layer::Left, screen.Get(), &part);
            c.Take(CompositorD3D9::Layer::Right, screen.Get(), &part);
        }
        if (window || headset) {
            if (!bridge_) bridge_ = std::make_unique<BridgeD3D9>(device, bridgeOn_, BridgeD3D9::Order::RedLast);
            // Only a 3D display's eyes are swapped, and where the window and the headset are both on they have one picture.
            ShaderConstants wide = k;
            if (!window) wide.swapEyes = 0;
            bridge_->Carry({c.Wide(wide)});
            if (ID3D11Texture2D* const picture = bridge_->Picture(0)) {
                const UINT across = static_cast<UINT>(width) * 2, high = static_cast<UINT>(height);
                if (headset) {
                    if (!share_) share_ = std::make_unique<PictureShare>();
                    share_->Shown(bridge_->Handle(0), across, high);
                }
                if (window) window_.Show(bridge_->Device11(), bridge_->Context11(), picture, across, high);
            }
        }
        // What the game drew is on its window already, the mark to come.
        if (!whole && !split) return false;
        if (packing == Packing::Mono) {
            // One eye by itself has nothing to be apart from.
            for (float* const shift : {k.sceneShift, k.hudShift, k.aimShift}) shift[0] = shift[1] = 0;
        }
        // Windows draws the pointer over the game's window.
        if (!split) k.pointer[2] = 0;
        c.Compose(k, screen.Get(), size);
        if (whole && !saidShown_) {
            saidShown_ = true;
            log::Line("3d: the first frame with depth is shown, %d x %d, %s, on Direct3D 9", width, height,
                      frame.settings.enabled ? OutputName(frame.settings.output) : "for a headset");
        }
        return true;
    } catch (const std::exception& e) {
        // It can be lost in the middle of a frame.
        if (!d3d9::Lost(device)) Fail(e.what());
        return false;
    }
}

}  // namespace uht::stereo
