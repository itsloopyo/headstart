// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// The gun's, the vehicle's and the powers' reticles onto where the game's
// aim points.
//
// The game aims from its clean camera, and its HUD draws each reticle at a
// fixed spot on the screen: the gun's and the vehicle's across at the middle
// and down where the weapon's or vehicle's display behaviour says (the clip's
// _y), the powers' bracket where the targeting sets its _x and _y. After FEHudTargeting's
// update each frame, the direction through that spot on the clean camera is
// projected onto the screen the head drew, and the clip's _x and _y are set
// there through HUD variables of the backend's own, made and flushed by the
// game's own FEHudVariable code, so they reach the movie the way the game's
// values do. When the head is off the view, the clip goes back to the
// game's spot.
//
// The lock-on markers (the floating lock and the lock target's bracket) are
// placed from points the targeting projected through the clean camera. Their
// placing functions get the point where the same direction shows in the
// drawn view instead; the targeting's own copy of the point is left clean.
// Both are moved as directions, so a lean's shift of the eye is not counted.
namespace uht::titanium::hud {

void Install(const found::Hud& hud);

}  // namespace uht::titanium::hud
