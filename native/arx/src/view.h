// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "config.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what Arx Fatalis draws, never on the camera it plays with.
// The frame's render makes the player's camera the active one once it has
// filled it from the player; from then until the render returns the camera
// holds the head-posed eye and angles, so the camera's preparation, the
// portal and frustum culls and every projection read the drawn view, and the
// clean ones are back before the game's next frame reads it. The head's roll goes on the
// camera's roll angle, which the engine's older projections draw, onto what
// the others put on the screen, and onto the view matrix Direct3D draws the
// level's rooms with (discover.h, Roll).
//
// The crosshair is drawn where the clean aim, traced through the level, shows
// on the drawn screen, and the mouse look pick, which the game makes from the
// screen positions the last render gave each object, asks about that same
// point of the last drawn frame.
namespace uht::arx::view {

// `lean` keeps a lean out of the level's walls; a null query leaves it as the
// tracker asks.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean);

// Why the crosshair is not moved: its draw, or the line walk the aim is traced
// with, was not found. "" when it is moved.
std::string CrosshairOff();

}  // namespace uht::arx::view
