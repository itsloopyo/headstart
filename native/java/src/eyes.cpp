// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "feature_log.h"
#include "vr/vr_math.h"

namespace uht::java {
namespace {

namespace log = cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

constexpr double kCmPerMetre = 100;
// How far off what sits on a 3D screen itself is, as in the other games seen through a player's eyes.
constexpr double kScreenCm = 100;

double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

cu::FVector ToUnreal(const Vec3& v) { return {v.x, v.y, v.z}; }

// The middle of the left lens's picture, as much of it as has the window's shape.
std::array<int, 4> PartFor(const vr::Edges& lens, const stereo::VkPicture& eye, const stereo::VkPicture& window) {
    const double shape = (lens.right - lens.left) / (lens.up - lens.down), wanted = static_cast<double>(window.width) / window.height;
    const int w = shape > wanted ? static_cast<int>(std::lround(eye.width * wanted / shape)) : eye.width;
    const int h = shape > wanted ? eye.height : static_cast<int>(std::lround(eye.height * shape / wanted));
    const int x = (eye.width - w) / 2, y = (eye.height - h) / 2;
    return {x, y, x + w, y + h};
}

}  // namespace

Eyes::Eyes(std::wstring settingsFile)
    : presenter_(std::move(settingsFile), {false, false}, [](IDXGISwapChain* swap) { return swap->Present(0, 0); }) {}

Eyes::~Eyes() = default;

bool Eyes::Wanted() { return !refused_ && presenter_.Wanted(); }

void Eyes::Refuse(const std::string& why) {
    if (refused_.exchange(true)) return;
    feature::Off("stereo", why);
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
}

void Eyes::LetGo() {
    if (!std::exchange(holds_, false)) return;
    headset_.Down();
    presenter_.LetGo();
    bridge_.reset();
}

Eyes::Mode Eyes::Begin() {
    plan_.reset();
    drawn_.reset();
    mode_ = kOff;
    const bool on = !refused_;
    if (headset_.Begin(on && presenter_.VrOn())) {
        mode_ = headset_.Now() ? kHeadset : kHeadsetFlat;
    } else if (on && presenter_.Wanted()) {
        plan_ = presenter_.Begin(kScreenCm);
        mode_ = plan_ ? kDeep : kFlat;
    } else {
        LetGo();
    }
    if (mode_ != kHeadset) Sits();
    return mode_;
}

void Eyes::Sits() {
    body_.reset();
    aimDepth_ = {};
}

cu::FVector Eyes::Walled(OffWalls& hold, double skinCm, const Vec3& from, const cu::FVector& lean, const view::LeanQuery& walls) {
    // As PoseApplier's: a camera cut or a gap brings no walls along.
    constexpr double kCutCm = 100, kCutMs = 250, kMostMs = 100;
    const double now = NowMs(), gap = now - std::exchange(hold.atMs, now);
    const Vec3 had = std::exchange(hold.from, from);
    if (gap > kCutMs || std::hypot(from.x - had.x, from.y - had.y, from.z - had.z) > kCutCm) hold.clamp.Reset();
    if (!walls.query || !view::CollisionEnabled()) return lean;
    // An eye is off to the side of the head's middle, so that is held that much further off the walls.
    hold.clamp.SetSettings({static_cast<float>(headset::kEyeAsideCm + skinCm), view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed = hold.clamp.Apply({static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)},
                                                              {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                                                              static_cast<float>(std::min(gap, kMostMs) / 1000), walls.query, walls.context);
    return {allowed.x, allowed.y, allowed.z};
}

std::optional<Eyes::Standing> Eyes::Stand(const Vec3& location, const Rot& rotation, const Zoomed& zoomed, const view::LeanQuery& walls) {
    const vr::View* const view = mode_ == kHeadset ? headset_.Now() : nullptr;
    if (!view) return std::nullopt;
    const cu::FRotator faces{rotation.pitch, rotation.yaw, rotation.roll};
    const cu::FQuat4d base = headset::Base(faces, vr::AimLimitsOf(*view), body_);
    body_ = base;
    Standing s;
    const cu::FVector off = headset::FromClean(
        ToUnreal(location), headset::Rise(*view, base, kCmPerMetre), headset::Lean(*view, base, kCmPerMetre),
        [&](const cu::FVector& at, const cu::FVector& way) { return Walled(rise_, headset::kRiseSkinCm, {at.X, at.Y, at.Z}, way, walls); },
        [&](const cu::FVector& at, const cu::FVector& way) { return Walled(lean_, 0, {at.X, at.Y, at.Z}, way, walls); });
    s.head = headset::Head(*view, base, ToUnreal(location), off);
    s.off = headset::HeadOff(cu::QuatToRotator(s.head.turn), faces);
    s.width = static_cast<int>(view->width);
    s.height = static_cast<int>(view->height);
    s.eyes = {view->eyes[0], view->eyes[1]};
    drawn_ = Drawn{headset_.DrawWithHud(), {headset::EyeOf(*view, 0, s.head, kCmPerMetre), headset::EyeOf(*view, 1, s.head, kCmPerMetre)}, s.head.at, faces};
    const double times = zoom_.Update(zoomed.fov, zoomed.through, false, NowMs(), zoomed.setting);
    if (headset_.KeepsGlass(times > 1)) {
        drawn_->glass = true;
        s.glass = vr::GlassPixels(*view);
        s.glassLens = vr::GlassLens(times);
    }
    return s;
}

void Eyes::AimFrom(const Vec3& from, const Vec3& way, double along, bool marked) {
    if (!drawn_) return;
    if (marked) headset_.MarkAt(drawn_->slot, headset::AimMarks(drawn_->eyes, ToUnreal(from), ToUnreal(way), kCmPerMetre, along, aimDepth_, NowMs()));
    if (!drawn_->glass) return;
    const double depth = glassDepth_.Update(static_cast<float>(along / kCmPerMetre), NowMs()) * kCmPerMetre;
    headset_.GlassAt(drawn_->slot, headset::GlassAt(drawn_->eyes, drawn_->head, {from.x + way.x * depth, from.y + way.y * depth, from.z + way.z * depth},
                                                    cu::QuatFromEulerDeg(drawn_->faces.Pitch, drawn_->faces.Yaw, drawn_->faces.Roll), kCmPerMetre));
}

void Eyes::CrosshairAt(double x, double y, double distance) {
    if (plan_ && distance > 1) plan_->depth = presenter_.AimAt(plan_->slot, static_cast<float>(x), static_cast<float>(y), distance);
}

double Eyes::Apart(double scaleX) const { return plan_ ? stereo::Separation(plan_->depth, scaleX) : 0; }

std::optional<stereo::BridgeVk::Work> Eyes::Take(const stereo::VkGame& game, const Pictures& pictures) {
    if (bridge_ && !bridge_->On(game.device)) LetGo();
    if (!bridge_) {
        // MinHook is what the mouse pointer is kept off a 3D screen with.
        cameraunlock::hooks::InitializeHooksOrThrow();
        bridge_ = std::make_unique<stereo::BridgeVk>(game);
        // The game's window shows nothing of Direct3D's, so there is no Present to hook.
        view::StartAimMarker(view::Renderer::Other, "Vulkan");
        holds_ = true;
        log::Line("3d: the game draws with Vulkan, %d x %d; its pictures go through Direct3D 11", pictures.window.width, pictures.window.height);
    }
    bridge_->Check();
    taking_ = pictures.eyes.has_value();
    window_ = pictures.window;
    if (!taking_) return bridge_->Take(nullptr, pictures.screen);
    const auto& eyes = *pictures.eyes;
    if (!drawn_) return bridge_->Take(eyes.data(), pictures.screen);
    const vr::View* const view = headset_.Now();
    if (!view) throw std::logic_error("a frame for the headset with no view");
    stereo::VkWindow shown{pictures.window};
    std::ranges::copy(PartFor(headset::EdgesOf(view->eyes[0].fov), eyes[0], pictures.window), shown.part);
    return bridge_->Take(eyes.data(), pictures.screen, &shown, pictures.glass ? &*pictures.glass : nullptr);
}

std::optional<stereo::BridgeVk::Work> Eyes::Taken() {
    stereo::BridgeVk& b = *bridge_;
    b.Taken();
    if (headset_.Up()) {
        // Both hand their pictures to HeadStart by the same name.
        if (!headset_.Shows()) presenter_.LetGo();
        std::optional<stereo::SplitD3D11::Pictures> pictures;
        if (taking_ && drawn_) pictures = {b.Eyes(), b.Screen()};
        // A frame drawn deep as the headset took over has no picture for it, and the last one stays.
        if (pictures || !taking_) headset_.Show(b.Device(), b.Screen(), pictures, drawn_ ? drawn_->slot : 0, b.Glass());
        b.Done();
        return std::nullopt;
    }
    headset_.Down();
    if (taking_ && plan_) presenter_.TookAll(b.Device(), b.Context(), b.Eyes(), b.Screen(), plan_->slot);
    b.Context()->CopyResource(b.Packed(), b.Screen());
    const bool drew = presenter_.Present(b.Device(), b.Context(), b.Packed(), view::Mark{});
    b.Done();
    if (!drew) return std::nullopt;
    return b.Back(window_);
}

}  // namespace uht::java
