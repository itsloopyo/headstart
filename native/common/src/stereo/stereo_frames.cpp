// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_frames.h"

#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"

namespace uht::stereo {
namespace {

namespace log = ::cameraunlock::logging;

// How far round the crosshair the HUD is as deep as what the aim is on, and where that has worn off.
constexpr float kAimReach[2] = {0.10f, 0.30f};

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

void FramePlans::Fail(const std::string& why) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (!failure_.empty()) return;
    failure_ = why;
    log::Line("%s; 3D stays off until the game is started again", why.c_str());
    feature::Off("stereo", why);
}

std::string FramePlans::Failure() {
    const std::lock_guard<std::mutex> hold(lock_);
    return failure_;
}

void FramePlans::HudWrites(HudLayer hud) {
    const std::lock_guard<std::mutex> hold(lock_);
    hud_ = hud;
}

bool FramePlans::Wanted() { return settings_.Now().On() && Failure().empty(); }

bool FramePlans::VrOn() { return settings_.Now().headset; }

std::optional<Plan> FramePlans::Begin(double screenAt) {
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

Depth FramePlans::AimAt(int slot, float x, float y, double distance, bool between) {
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
    f.aimBetween = between;
    f.depth = Eased(f.depth, eased);
    return f.depth;
}

FramePlans::Frame FramePlans::Planned(int slot) {
    const std::lock_guard<std::mutex> hold(lock_);
    return frames_[slot];
}

ShaderConstants FramePlans::Constants(const Frame& frame, bool whole, int width, int height, const view::Mark& mark) {
    const Packing packing = WindowPacking(frame.settings);
    ShaderConstants k;
    k.packing = static_cast<int>(packing);
    k.swapEyes = frame.settings.swapEyes;
    k.size[0] = static_cast<float>(width);
    k.size[1] = static_cast<float>(height);
    Set(k.hudShift, FlatShift(frame.settings.hudDepth / 100), width);
    if (whole) {
        k.hud = 1;
        k.hudAlphaSquared = frame.hud.alphaSquared;
        k.linearBlend = frame.hud.linear;
        Set(k.sceneShift, SceneShift(frame.depth), width);
        const Shift aim = frame.aimBetween ? ShiftBetween(frame.depth, frame.aimDistance) : ShiftAt(frame.depth, frame.aimDistance);
        Set(k.aimShift, frame.aimed ? aim : FlatShift(frame.settings.hudDepth / 100), width);
        if (frame.aimed) {
            k.aim[0] = frame.aimX;
            k.aim[1] = frame.aimY;
            k.aimReach[0] = kAimReach[0];
            k.aimReach[1] = kAimReach[1];
        }
    }
    if (mark.shown) {
        k.mark[0] = mark.x;
        k.mark[1] = mark.y;
        k.markOpacity = mark.opacity;
    }
    return k;
}

}  // namespace uht::stereo
