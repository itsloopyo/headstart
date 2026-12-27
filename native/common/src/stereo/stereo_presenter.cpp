// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_presenter.h"

#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

namespace uht::stereo {
namespace {

namespace log = ::cameraunlock::logging;
using Microsoft::WRL::ComPtr;

// PresenterD3D11::Step as bits of taken_.
constexpr int kTookLeft = 1, kTookHud = 2, kTookRight = 4;

// What the game is drawing into: the picture Present shows, or one that is resolved into it.
struct Target {
    ComPtr<ID3D11RenderTargetView> view;
    ComPtr<ID3D11Texture2D> texture;
};

Target Bound(ID3D11DeviceContext* context) {
    Target t;
    context->OMGetRenderTargets(1, &t.view, nullptr);
    if (!t.view) throw std::runtime_error("3D: the game had no picture bound where its frame was to be taken");
    ComPtr<ID3D11Resource> resource;
    t.view->GetResource(&resource);
    if (FAILED(resource.As(&t.texture))) throw std::runtime_error("3D: the game draws its frame into something other than a 2D picture");
    return t;
}

}  // namespace

void PresenterD3D11::Took(Step step, int slot) {
    if (!compositor_ || !Failure().empty()) return;
    try {
        const int bit = 1 << static_cast<int>(step), others = (kTookLeft | kTookHud) & ~bit;
        const bool follows = slot_ == slot && taken_ == others;
        if (!follows) {
            taken_ = 0;
            // The frame's earlier steps were for a frame that has been shown since.
            if (step == Step::Right) return;
            slot_ = slot;
            upsideDown_ = false;
            behind_ = marked_ = wiped_ = false;
        }
        const Target target = Bound(context_.Get());
        CompositorD3D11& c = *compositor_;
        switch (step) {
            case Step::Left: {
                c.Take(CompositorD3D11::Layer::Left, target.texture.Get());
                constexpr float kNothing[4] = {0, 0, 0, 0};
                context_->ClearRenderTargetView(target.view.Get(), kNothing);
                break;
            }
            case Step::Hud: {
                c.Take(CompositorD3D11::Layer::Hud, target.texture.Get());
                constexpr float kBlack[4] = {0, 0, 0, 1};
                context_->ClearRenderTargetView(target.view.Get(), kBlack);
                break;
            }
            case Step::Right: c.Take(CompositorD3D11::Layer::Right, target.texture.Get()); break;
        }
        taken_ |= bit;
    } catch (const std::exception& e) {
        taken_ = 0;
        Fail(e.what());
    }
}

void PresenterD3D11::TookAll(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* eyes, ID3D11Texture2D* hud, int slot,
                             bool upsideDown, ID3D11Texture2D* behind, bool marked, bool wiped) {
    if (!Failure().empty()) return;
    try {
        Use(device, context);
        D3D11_TEXTURE2D_DESC desc;
        eyes->GetDesc(&desc);
        const UINT half = desc.Width / 2;
        compositor_->Take(CompositorD3D11::Layer::Left, eyes, {0, 0, 0, half, desc.Height, 1});
        compositor_->Take(CompositorD3D11::Layer::Right, eyes, {half, 0, 0, half * 2, desc.Height, 1});
        compositor_->Take(CompositorD3D11::Layer::Hud, hud);
        if (behind) compositor_->Take(CompositorD3D11::Layer::Behind, behind);
        behind_ = behind != nullptr;
        marked_ = marked;
        wiped_ = wiped;
        slot_ = slot;
        upsideDown_ = upsideDown;
        taken_ = kTookLeft | kTookHud | kTookRight;
    } catch (const std::exception& e) {
        taken_ = 0;
        Fail(e.what());
    }
}

bool PresenterD3D11::DrawBehind(ID3D11Texture2D* to) {
    if (!compositor_ || !Failure().empty()) return false;
    try {
        compositor_->DrawBehind(to, marked_);
        return true;
    } catch (const std::exception& e) {
        Fail(e.what());
        return false;
    }
}

void PresenterD3D11::LetGo() {
    taken_ = 0;
    // A frame planned before the next Present would find nothing to take its pictures.
    Unpresented();
    window_.Close();
    share_.reset();
    compositor_.reset();
    context_.Reset();
    pointer_.Forget();
    KeepPointerOff(false);
    KeepPointerIn(false);
}

void PresenterD3D11::Use(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (compositor_ && compositor_->Device() == device) return;
    compositor_ = std::make_unique<CompositorD3D11>(device, context);
    context_ = context;
    pointer_.Forget();
}

void PresenterD3D11::ShowInHeadset(ShaderConstants constants) {
    constants.swapEyes = 0;
    compositor_->Wide(constants);
    if (!share_) share_ = std::make_unique<PictureShare>();
    share_->Shown(compositor_->ShareWide(), static_cast<UINT>(constants.size[0]) * 2, static_cast<UINT>(constants.size[1]));
}

void PresenterD3D11::ShowInWindow(const ShaderConstants& constants) {
    ID3D11Texture2D* const picture = compositor_->Wide(constants);
    window_.Show(compositor_->Device(), context_.Get(), picture, static_cast<UINT>(constants.size[0]) * 2, static_cast<UINT>(constants.size[1]));
}

bool PresenterD3D11::Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    const bool whole = taken_ == (kTookLeft | kTookHud | kTookRight);
    taken_ = 0;
    Presented();
    if (!Failure().empty()) {
        // A window of ours would stay over the game's, and the mouse pointer hidden.
        LetGo();
        return false;
    }
    if (!whole && !Now().On()) {
        // The layers are three pictures of the screen's size.
        LetGo();
        return false;
    }
    try {
        Use(device, context);
        const Frame frame = whole ? Planned(slot_) : Frame{Now()};
        const Packing packing = WindowPacking(frame.settings);
        const bool split = SplitsPicture(packing), headset = frame.settings.headset;
        const bool window = frame.settings.enabled && frame.settings.output == Output::FullSideBySide;
        if (!window) window_.Close();
        if (share_ && !headset) share_->None();
        KeepPointerOff(split || window);
        KeepPointerIn(window);
        if (!whole && !split && !window && !headset) return false;
        D3D11_TEXTURE2D_DESC desc;
        screen->GetDesc(&desc);
        const int width = static_cast<int>(desc.Width);
        CompositorD3D11& c = *compositor_;
        ShaderConstants k = Constants(frame, whole, width, static_cast<int>(desc.Height), mark);
        if (split || window || headset) pointer_.Place(k.pointer, PointerOver(), [&](const PointerImage& i) { c.SetPointer(i.bgra.data(), i.width, i.height); });
        if (whole) {
            k.hudCoarse = c.HudIsCoarse();
            k.hudOver = behind_;
            k.eyesMarked = marked_;
            k.hudWiped = wiped_;
            k.eyesUpsideDown = upsideDown_;
        } else {
            c.Take(CompositorD3D11::Layer::Left, screen);
            c.Take(CompositorD3D11::Layer::Right, screen);
        }
        if (headset) ShowInHeadset(k);
        if (window) ShowInWindow(k);
        // What the game drew is on its window already, the mark to come.
        if (!whole && !split) return false;
        if (packing == Packing::Mono) {
            // One eye by itself has nothing to be apart from.
            for (float* const shift : {k.sceneShift, k.hudShift, k.aimShift}) shift[0] = shift[1] = 0;
        }
        // Windows draws the pointer over the game's window.
        if (!split) k.pointer[2] = 0;
#ifdef UHT_DEV_INPUT
        // A test asks for the next frame's pictures by making the file.
        if (whole && DeleteFileW((SettingsAt() + L".dump").c_str())) c.Dump(SettingsAt());
#endif
        c.Compose(k, screen);
        if (whole && !saidShown_) {
            saidShown_ = true;
            log::Line("3d: the first frame with depth is shown, %d x %u, %s", width, desc.Height,
                      frame.settings.enabled ? OutputName(frame.settings.output) : "for a headset");
        }
        return true;
    } catch (const std::exception& e) {
        Fail(e.what());
        return false;
    }
}

}  // namespace uht::stereo
