// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_reticle.h"

#include <cameraunlock/logging/file_log.h>

#include "rw_lean.h"
#include "rw_live.h"

namespace uht::rw::reticle {
namespace {

namespace log = cameraunlock::logging;

bool g_loggedFirst = false;
bool g_loggedUnreadable = false;

}  // namespace

void Move(const profile::Reticle& r, double cmPerUnit, const CameraAxes& clean, const CameraAxes& posed, const V2& gameWindow,
          const V2& window, double hudScale, std::vector<FloatWrite>& writes) {
    if (r.onlyWhile) {
        const std::optional<bool> on = live::Truth(*r.onlyWhile);
        if (!on && !g_loggedUnreadable) {
            g_loggedUnreadable = true;
            log::Line("view: [reticle] while (%s) cannot be read; the crosshair stays where the game put it", r.onlyWhile->text.c_str());
        }
        if (!on.value_or(false)) return;
    }
    float* x = live::WritableFloat(r.x);
    float* y = live::WritableFloat(r.y);
    if (!x || !y) return;
    V3 aim;
    if (!Aim(r, clean, gameWindow, *x, *y, aim)) return;
    V3 point = clean.eye + aim * (r.shared.distanceCm / cmPerUnit);
    if (lean::Ready()) {
        const lean::Hit hit = lean::Cast(clean.eye, point, true);
        if (hit.hit) point = hit.point;
    }
    double toX = 0, toY = 0;
    if (!Place(r, posed, window, point, toX, toY, hudScale)) return;
    if (!g_loggedFirst) {
        g_loggedFirst = true;
        log::Line("view: the crosshair first moved from %.1f %.1f to %.1f %.1f (%s and %s)", *x, *y, toX, toY, r.x.c_str(), r.y.c_str());
    }
    writes.push_back({x, *x, static_cast<float>(toX)});
    writes.push_back({y, *y, static_cast<float>(toY)});
    *x = static_cast<float>(toX);
    *y = static_cast<float>(toY);
}

void MoveOnFrame(const profile::Reticle& r, double cmPerUnit, const CameraAxes& clean, const CameraAxes& posed, float gameHalfWidth,
                 const V2& drawn, std::vector<FloatWrite>& writes) {
    Move(r, cmPerUnit, clean, posed, {gameHalfWidth, drawn.y}, drawn, 1.0, writes);
}

void PutBack(std::vector<FloatWrite>& writes) {
    for (const FloatWrite& w : writes)
        if (*w.at == w.after) *w.at = w.before;
    writes.clear();
}

}  // namespace uht::rw::reticle
