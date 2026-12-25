// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_presenter.h"

#include <shellapi.h>

#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"

namespace uht::stereo {
namespace {

namespace log = ::cameraunlock::logging;
using Microsoft::WRL::ComPtr;

#ifdef UHT_DEV_INPUT
// A test runs while someone is at the machine, and must not cover what they are doing.
constexpr bool kWindowBehind = true;
bool InFront() { return true; }
#else
constexpr bool kWindowBehind = false;
bool InFront() { return GameInFront(); }
#endif

// How far round the crosshair the HUD is as deep as what the aim is on, and where that has worn off.
constexpr float kAimReach[2] = {0.10f, 0.30f};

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

void Set(float (&to)[2], const Shift& shift, int width) {
    to[0] = static_cast<float>(WholePixels(shift.left, width));
    to[1] = static_cast<float>(WholePixels(shift.right, width));
}

}  // namespace

Packing WindowPacking(const Settings& settings) {
    if (!settings.enabled) return Packing::Mono;
    switch (settings.output) {
        case Output::HalfSideBySide: return Packing::HalfSideBySide;
        case Output::TopBottom: return Packing::TopBottom;
        case Output::RowInterleaved: return Packing::RowInterleaved;
        case Output::RedCyan: return Packing::RedCyan;
        case Output::FullSideBySide: return Packing::Mono;
    }
    throw std::logic_error("WindowPacking: no such output");
}

void PresenterD3D11::Fail(const std::string& why) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (!failure_.empty()) return;
    failure_ = why;
    log::Line("%s; 3D stays off until the game is started again", why.c_str());
    feature::Off("stereo", why);
}

std::string PresenterD3D11::Failure() {
    const std::lock_guard<std::mutex> hold(lock_);
    return failure_;
}

void PresenterD3D11::HudWrites(HudLayer hud) {
    const std::lock_guard<std::mutex> hold(lock_);
    hud_ = hud;
}

bool PresenterD3D11::Wanted() { return settings_.Now().On() && Failure().empty(); }

bool PresenterD3D11::VrOn() { return settings_.Now().headset; }

std::optional<Plan> PresenterD3D11::Begin(double screenAt) {
    const Settings settings = settings_.Now();
    if (!settings.On() || unpresented_.load() >= kUnpresented) return std::nullopt;
    const std::lock_guard<std::mutex> hold(lock_);
    if (!failure_.empty()) return std::nullopt;
    const Plan plan{{settings.depth / 100, screenAt * settings.popOut}, next_, settings.hudDepth / 100};
    next_ = (next_ + 1) % kSlots;
    ++unpresented_;
    frames_[plan.slot] = {settings, plan.depth, hud_};
    return plan;
}

Depth PresenterD3D11::AimAt(int slot, float x, float y, double distance) {
    const ULONGLONG now = GetTickCount64();
    // A crosshair back after a menu starts at its new distance.
    if (now - aimedAt_ > 500) aim_.Reset();
    const double eased = aim_.Step(distance, static_cast<double>(now - aimedAt_) / 1000);
    aimedAt_ = now;
    const std::lock_guard<std::mutex> hold(lock_);
    Frame& f = frames_[slot];
    f.aimed = true;
    f.aimX = x;
    f.aimY = y;
    f.aimDistance = eased;
    f.depth = Eased(f.depth, eased);
    return f.depth;
}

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
    unpresented_.store(kUnpresented);
    window_.reset();
    share_.reset();
    compositor_.reset();
    context_.Reset();
    pointer_ = nullptr;
    KeepPointerOff(false);
    KeepPointerIn(false);
}

void PresenterD3D11::Use(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (compositor_ && compositor_->Device() == device) return;
    compositor_ = std::make_unique<CompositorD3D11>(device, context);
    context_ = context;
    pointer_ = nullptr;
}

void PresenterD3D11::DrawPointer(ShaderConstants& constants) {
    const std::optional<PointerNow> now = PointerOver();
    if (!now) return;
    if (now->cursor != pointer_) {
        std::optional<PointerImage> image = ImageOf(now->cursor);
        if (!image) return;
        pointerImage_ = std::move(*image);
        compositor_->SetPointer(pointerImage_.bgra.data(), pointerImage_.width, pointerImage_.height);
        pointer_ = now->cursor;
    }
    const float w = static_cast<float>(now->width), h = static_cast<float>(now->height);
    constants.pointer[0] = now->x - static_cast<float>(pointerImage_.hotX) / w;
    constants.pointer[1] = now->y - static_cast<float>(pointerImage_.hotY) / h;
    constants.pointer[2] = static_cast<float>(pointerImage_.width) / w;
    constants.pointer[3] = static_cast<float>(pointerImage_.height) / h;
}

void PresenterD3D11::ShowInHeadset(ShaderConstants constants) {
    constants.swapEyes = 0;
    compositor_->Wide(constants);
    if (!share_) share_ = std::make_unique<PictureShare>();
    share_->Shown(compositor_->ShareWide(), static_cast<UINT>(constants.size[0]) * 2, static_cast<UINT>(constants.size[1]));
}

void PresenterD3D11::ShowInWindow(const ShaderConstants& constants) {
    ID3D11Texture2D* const picture = compositor_->Wide(constants);
    const UINT width = static_cast<UINT>(constants.size[0]) * 2, height = static_cast<UINT>(constants.size[1]);
    if (window_ && !window_->Is(width, height)) window_.reset();
    if (!window_) {
        const ULONGLONG now = GetTickCount64();
        if (now < lookAgain_) return;
        lookAgain_ = now + 1000;
        QUERY_USER_NOTIFICATION_STATE state{};
        if (SUCCEEDED(SHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN) {
            if (!saidFullScreen_) log::Line("3d: the game has the screen to itself, and the full width picture needs it in a window or borderless");
            saidFullScreen_ = true;
            return;
        }
        const HWND game = GameWindow();
        if (!game) return;
        window_ = std::make_unique<OutputWindow>(game, width, height, present_, &InFront, kWindowBehind);
    }
    window_->Show(compositor_->Device(), context_.Get(), picture);
}

bool PresenterD3D11::Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    const bool whole = taken_ == (kTookLeft | kTookHud | kTookRight);
    taken_ = 0;
    unpresented_.store(0);
    if (!Failure().empty()) {
        // A window of ours would stay over the game's, and the mouse pointer hidden.
        LetGo();
        return false;
    }
    if (!whole && !settings_.Now().On()) {
        // The layers are three pictures of the screen's size.
        LetGo();
        return false;
    }
    try {
        Use(device, context);
        Frame frame;
        if (whole) {
            const std::lock_guard<std::mutex> hold(lock_);
            frame = frames_[slot_];
        } else {
            frame.settings = settings_.Now();
        }
        const Packing packing = WindowPacking(frame.settings);
        const bool split = SplitsPicture(packing), headset = frame.settings.headset;
        const bool window = frame.settings.enabled && frame.settings.output == Output::FullSideBySide;
        if (!window) window_.reset();
        if (share_ && !headset) share_->None();
        KeepPointerOff(split || window);
        KeepPointerIn(window);
        if (!whole && !split && !window && !headset) return false;
        D3D11_TEXTURE2D_DESC desc;
        screen->GetDesc(&desc);
        const int width = static_cast<int>(desc.Width);
        CompositorD3D11& c = *compositor_;
        ShaderConstants k;
        k.packing = static_cast<int>(packing);
        k.swapEyes = frame.settings.swapEyes;
        k.size[0] = static_cast<float>(desc.Width);
        k.size[1] = static_cast<float>(desc.Height);
        Set(k.hudShift, FlatShift(frame.settings.hudDepth / 100), width);
        if (split || window || headset) DrawPointer(k);
        if (whole) {
            k.hud = 1;
            k.hudAlphaSquared = frame.hud.alphaSquared;
            k.linearBlend = frame.hud.linear;
            k.hudCoarse = c.HudIsCoarse();
            k.hudOver = behind_;
            k.eyesMarked = marked_;
            k.hudWiped = wiped_;
            k.eyesUpsideDown = upsideDown_;
            Set(k.sceneShift, SceneShift(frame.depth), width);
            Set(k.aimShift, frame.aimed ? ShiftAt(frame.depth, frame.aimDistance) : FlatShift(frame.settings.hudDepth / 100), width);
            if (frame.aimed) {
                k.aim[0] = frame.aimX;
                k.aim[1] = frame.aimY;
                k.aimReach[0] = kAimReach[0];
                k.aimReach[1] = kAimReach[1];
            }
        } else {
            c.Take(CompositorD3D11::Layer::Left, screen);
            c.Take(CompositorD3D11::Layer::Right, screen);
        }
        if (mark.shown) {
            k.mark[0] = mark.x;
            k.mark[1] = mark.y;
            k.markOpacity = mark.opacity;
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
        if (whole && DeleteFileW((settings_.File() + L".dump").c_str())) c.Dump(settings_.File());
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
