// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "rw_math.h"
#include "rw_profile.h"
#include "rw_widescreen.h"

// The game's own crosshair ([reticle]), moved for the frame being drawn to
// where the clean aim lands on the posed view, and put back once it is drawn.
namespace uht::rw::reticle {

// The units the game holds the crosshair's place in: a fraction of the
// screen, or the HUD's own units.
inline double ScreenFraction(double held, double hudUnits) { return hudUnits > 0 ? held / hudUnits : held; }
inline double Held(double fraction, double hudUnits) { return hudUnits > 0 ? fraction * hudUnits : fraction; }

// The clean aim through a crosshair the game holds at (x, y), through the
// view window the game gave the camera (before [widescreen] widened it: the
// game aims as it would on its own screen); false when that place is off the
// screen.
inline bool Aim(const profile::Reticle& r, const CameraAxes& clean, const V2& window, double x, double y, V3& direction) {
    const double fx = ScreenFraction(x, r.hudWidth), fy = ScreenFraction(y, r.hudHeight);
    if (!(fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1)) return false;
    direction = RayThrough(clean, fx, fy, window.x, window.y);
    return true;
}

// Where the crosshair goes, as the game holds it, for the posed view to show
// it on `point`; false when the point is behind the posed view. `window` is
// the view window the picture is drawn through, and `hudScale` how far the
// HUD is pulled in to the middle of the screen (widescreen::HudScale).
inline bool Place(const profile::Reticle& r, const CameraAxes& posed, const V2& window, const V3& point, double& x, double& y,
                  double hudScale = 1.0) {
    double fx = 0, fy = 0;
    if (!Project(posed, point, window.x, window.y, fx, fy)) return false;
    x = Held(widescreen::PlacedFraction(fx, hudScale), r.hudWidth);
    y = Held(fy, r.hudHeight);
    return true;
}

struct FloatWrite {
    float* at = nullptr;
    float before = 0, after = 0;
};

// The aim point is what the game's line test (lean::Cast) meets along the
// clean aim, or with no line test (a profile with [collision] off) the point
// [reticle] distance_m down it; the crosshair moves to where that point lands
// on the posed view, its writes going on `writes`. Without a line test a lean
// leaves the crosshair off what the shot meets, by an angle of about the lean
// times (1 / distance_m - 1 / the distance to what it meets): none where the
// two distances agree, and none with no lean. Nothing is written while
// [reticle] while reads false or cannot be read, or the crosshair is off the
// screen, or the point is behind the posed view.
// `gameWindow` is the view window the game gave the camera, `window` the one
// it draws through, and `hudScale` how far the HUD is pulled in to the middle
// of the screen (widescreen::HudScale), 1 where it is drawn across the whole
// screen.
void Move(const profile::Reticle& r, double cmPerUnit, const CameraAxes& clean, const CameraAxes& posed, const V2& gameWindow,
          const V2& window, double hudScale, std::vector<FloatWrite>& writes);

// Move on the [camera] frame path, whose HUD is drawn across the whole screen:
// the game's window is `gameHalfWidth` across and as high as the drawn one.
void MoveOnFrame(const profile::Reticle& r, double cmPerUnit, const CameraAxes& clean, const CameraAxes& posed, float gameHalfWidth,
                 const V2& drawn, std::vector<FloatWrite>& writes);

// Puts back each write that still holds what was written, and empties the
// list; a value the game has written since is left as it is.
void PutBack(std::vector<FloatWrite>& writes);

}  // namespace uht::rw::reticle
