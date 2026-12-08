// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game_fov.h"
#include "steady_clock.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include <cameraunlock/logging/file_log.h>

namespace uht::view {
namespace {

namespace cam = ::cameraunlock::camera;
namespace log = ::cameraunlock::logging;

std::atomic<double> g_gameFov{0.0};
std::atomic<std::uint32_t> g_revision{0};

}  // namespace

void SetGameFov(double verticalDeg) {
    if (g_gameFov.exchange(verticalDeg, std::memory_order_relaxed) != verticalDeg)
        g_revision.fetch_add(1, std::memory_order_relaxed);
}

double GameFov() { return g_gameFov.load(std::memory_order_relaxed); }

std::uint32_t GameFovRevision() { return g_revision.load(std::memory_order_relaxed); }

double FovOverride::Draw(double gameDeg, bool aiming, cam::FovAxis axis, double aspect) {
    const std::int64_t now = NowUs();
    const double seconds = lastUs_ ? std::min(static_cast<double>(now - lastUs_) / 1e6, 0.1) : 0.0;
    lastUs_ = now;
    return DrawFor(seconds, gameDeg, aiming, axis, aspect);
}

double FovOverride::DrawFor(double seconds, double gameDeg, bool aiming, cam::FovAxis axis, double aspect) {
    const double target = GameFov();
    const bool read = std::isfinite(gameDeg) && gameDeg > 0 && gameDeg < 180;
    const bool own = own_ > 0 && own_ < 180 && share_ > 0;
    if (read && !aiming && !own) reference_.Add(gameDeg, seconds);
    // Before the reference has counted a frame, this frame's FOV is the best there is, unless
    // it is kept out of the reference: a scope, or a menu camera zooming onto its buttons,
    // would be drawn at the target and lose its zoom.
    const double learnt = reference_.Base();
    double base = base_ > 0 ? base_ : learnt > 0 ? learnt : read && !own && !aiming ? gameDeg : 0;
    if (own) {
        // With no game base known yet, first person's own FOV is the one there is.
        const double from = base > 0 ? std::tan(base * cam::fov::kHalfDegToRad) : std::tan(own_ * cam::fov::kHalfDegToRad);
        base = std::atan(from + share_ * (std::tan(own_ * cam::fov::kHalfDegToRad) - from)) / cam::fov::kHalfDegToRad;
    }
    lastBase_ = base;
    if (!keep_.empty()) {
        if (loggedTarget_ != target) {
            loggedTarget_ = target;
            log::Line("fov: %s at the game's own field of view whatever GameFov says (%.1f): the profile keeps it: %s",
                      what_.c_str(), target, keep_.c_str());
        }
        return gameDeg;
    }
    if (!(target > 0)) {
        if (loggedTarget_ != 0) {
            loggedTarget_ = 0;
            log::Line("fov: %s at the game's own field of view", what_.c_str());
        }
        return gameDeg;
    }
    if (!read || !(base > 0) || !(aspect > 0)) {
        if (!loggedUnread_) {
            loggedUnread_ = true;
            log::Line("fov: GameFov %.1f not applied to %s: %s", target, what_.c_str(),
                      !read     ? "the game's FOV did not read"
                      : !(base > 0) ? "no un-zoomed FOV known yet"
                                    : "no aspect ratio read");
        }
        return gameDeg;
    }
    loggedUnread_ = false;
    const double out = cam::fov::Rescale(gameDeg, base, target, axis, aspect);
    // Not logged mid-flight, where the base moves every frame.
    if ((!own || share_ >= 1) && (target != loggedTarget_ || std::fabs(base - loggedBase_) > cam::ZoomReference::kBinDeg)) {
        loggedTarget_ = target;
        loggedBase_ = base;
        const double targetOnAxis = cam::fov::FromVertical(target, axis, aspect);
        const char* axisName = axis == cam::FovAxis::Horizontal ? "horizontal" : "vertical";
        log::Line("fov: %s at GameFov %.1f vertical (%.1f %s at aspect %.3f) for the game's own %.1f (%s, %s); "
                  "zoomed views keep their ratio",
                  what_.c_str(), target, targetOnAxis, axisName, aspect, base, axisName,
                  own ? "first person's own" : base_ > 0 ? "its setting" : "the FOV drawn at longest");
    }
    return out;
}

}  // namespace uht::view
