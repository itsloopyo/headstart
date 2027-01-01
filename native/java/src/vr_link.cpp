// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_link.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "unity_vr.h"

namespace uht::java {
namespace {

namespace log = cameraunlock::logging;

// A mod that makes a new texture for each frame would be told of each.
constexpr std::size_t kMostSaid = 20;

double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void Put(const vr::Eye& from, HeadStartVrEye& to) {
    std::ranges::copy(from.fromHead.at, to.at);
    std::ranges::copy(from.fromHead.turn, to.turn);
    const vr::Edges e = vr::EdgesOf(from.fov.left, from.fov.right, from.fov.up, from.fov.down);
    to.left = e.left;
    to.right = e.right;
    to.up = e.up;
    to.down = e.down;
}

}  // namespace

std::int32_t VrLink::Begin(HeadStartVrFrame& out) {
    out = {};
    if (!std::exchange(featureOn_, true) && headset_.Cannot().empty()) feature::On("vr");
    const std::int32_t state = Look(out);
    state_.store(state, std::memory_order_release);
    return state;
}

std::int32_t VrLink::Look(HeadStartVrFrame& out) {
    const auto settings = settings_.Now();
    const bool on = settings.headset;
    const bool up = headset_.Begin(on);
    if (!headset_.Cannot().empty()) return HEADSTART_VR_FAILED;
    const bool monitor = settings.enabled && !on;
    if (monitor_.exchange(monitor) != monitor) {
        if (monitor) feature::On("stereo");
        else display_.End();
    }
    if (monitor) return display_.Begin(settings, ++frames_, out);
    if (!up) return on ? HEADSTART_VR_WAITING : HEADSTART_VR_OFF;
    if (!headset_.Now()) return HEADSTART_VR_FLAT;

    Begun begun{++frames_, headset_.DrawWithHud(), *headset_.Now()};
    if (!readsRaise_.load(std::memory_order_acquire)) {
        begun.view.head.at[1] -= begun.view.raise;
        begun.view.raise = 0;
    }
    const vr::View* const view = &begun.view;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        begun_[static_cast<std::size_t>(begun.slot)] = begun;
        panels_[begun.frame % panels_.size()] = {begun.frame, view->id};
    }
    out.frame = begun.frame;
    out.width = view->width;
    out.height = view->height;
    std::ranges::copy(view->head.at, out.head_at);
    std::ranges::copy(view->head.turn, out.head_turn);
    for (int eye = 0; eye < 2; ++eye) Put(view->eyes[eye], out.eyes[eye]);
    std::ranges::copy(view->panel, out.panel_turn);
    out.panel_width = vr::kHudWidth;
    out.panel_distance = vr::kHudDistance;
    const vr::AimLimits limits = vr::AimLimitsOf(*view);
    out.aim_left = limits.left;
    out.aim_right = limits.right;
    out.head_raise = view->raise;
    return HEADSTART_VR_WORLD;
}

// In Unity's axes, for which the marks are worked out already.
std::array<vr::Mark, 2> VrLink::MarksAt(const vr::View& view, const HeadStartVrPictures& pictures) {
    if (!(pictures.flags & HEADSTART_VR_AIM)) {
        depth_ = {};
        return {};
    }
    const unity::Vector3 head = unity::FromOpenXr(view.head.at);
    unity::Placed eyes[2];
    for (int eye = 0; eye < 2; ++eye) eyes[eye] = unity::EyeInWorld({}, {0, 0, 0, 1}, head, view.head, view.eyes[eye].fromHead, 1);
    std::array<vr::Mark, 2> marks = unity::AimMarks(eyes, {}, unity::FromOpenXr(pictures.aim), 1, depth_, NowMs());
    for (vr::Mark& mark : marks) mark.ring = std::tan(pictures.aim_ring);
    return marks;
}

std::int32_t VrLink::Misused(const std::string& why) {
    if (said_.size() < kMostSaid && said_.insert(why).second) log::Line("vr: the mod handed over a picture that cannot be shown: %s", why.c_str());
    return HEADSTART_VR_MISUSED;
}

std::uint64_t VrLink::PanelView(std::uint64_t frame, const Begun& world) {
    {
        const std::lock_guard<std::mutex> hold(lock_);
        const Panel* best = nullptr;
        for (const Panel& p : panels_)
            if (p.frame >= frame && p.view + kPanelViews >= world.view.id && (!best || p.frame < best->frame)) best = &p;
        if (best) return best->view;
    }
    const std::string why = "its HUD's frame was never begun";
    if (said_.size() < kMostSaid && said_.insert(why).second) log::Line("vr: the mod's HUD is shown where the picture's own frame has it: %s", why.c_str());
    return world.view.id;
}

std::int32_t VrLink::Show(const HeadStartVrPictures& pictures) {
    readsRaise_.store((pictures.flags & HEADSTART_VR_READS_RAISE) != 0, std::memory_order_release);
    if (!headset_.Cannot().empty()) return HEADSTART_VR_FAILED;
    if (monitor_) return display_.Show(pictures);
    // The headset, or VR altogether, went between the frame's beginning and now. The app looks for a headset once there is
    // a picture, so a flat one goes out before there is one.
    if (pictures.frame ? !headset_.Up() : State() == HEADSTART_VR_OFF) return HEADSTART_VR_BUSY;
    std::optional<Begun> begun;
    if (pictures.frame) {
        const std::lock_guard<std::mutex> hold(lock_);
        const auto at = std::ranges::find(begun_, pictures.frame, &Begun::frame);
        if (at != begun_.end()) begun = *at;
        // Six have been begun since, as where the graphics card stood still for a moment.
        else if (pictures.frame < std::ranges::max(begun_, {}, &Begun::frame).frame) return HEADSTART_VR_BUSY;
    }
    if (pictures.frame && !begun) return Misused("its frame was never begun");

    const auto texture = [](std::uint32_t name, std::uint32_t width, std::uint32_t height) {
        return stereo::GlPicture{name, static_cast<int>(width), static_cast<int>(height)};
    };
    const vr::GlPictures drawn{{texture(pictures.eyes[0], pictures.eye_width, pictures.eye_height), texture(pictures.eyes[1], pictures.eye_width, pictures.eye_height)},
                               texture(pictures.screen, pictures.screen_width, pictures.screen_height)};
    std::optional<int> slot;
    if (begun) {
        slot = begun->slot;
        headset_.MarkAt(*slot, MarksAt(begun->view, pictures));
        headset_.HudAt(*slot, pictures.hud_frame ? PanelView(pictures.hud_frame, *begun) : begun->view.id);
    } else {
        depth_ = {};
    }
    try {
        if (headset_.Show(drawn, slot, (pictures.flags & HEADSTART_VR_HUD_ALPHA_SQUARED) != 0)) return HEADSTART_VR_TAKEN;
    } catch (const stereo::NoGlPicture& e) {
        return Misused(e.what());
    }
    const std::string why = headset_.Cannot();
    if (why.empty()) return HEADSTART_VR_BUSY;
    CannotBe(why);
    return HEADSTART_VR_FAILED;
}

void VrLink::CannotBe(const std::string& why) {
    headset_.CannotBe(why);
    const std::lock_guard<std::mutex> hold(lock_);
    if (!std::exchange(featureOff_, true)) feature::Off("vr", why);
}

void VrLink::Broke(const char* what) {
    log::Line("vr: %s", what);
    CannotBe(what);
    state_.store(HEADSTART_VR_FAILED, std::memory_order_release);
}

}  // namespace uht::java
