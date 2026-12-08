// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "config.h"
#include "game.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what a MAX-FX game draws, never on the camera it plays
// with. From the frame's first P_Driver::beginScene to the endScene that
// closes it, the level camera's own matrix holds the head-posed rows; outside
// that the game reads and writes the clean ones. The level camera is a
// P_Camera inside an object whose classes include the profile's
// [level_camera] held_by (X_LevelRuntimeCamera unless it names another), the
// one P_Scene::render was last asked to draw through. A camera drawn from the
// level camera's clean view while it is posed is posed with it from then on.
//
// With the profile's [widescreen] and the Widescreen setting on, the level
// camera and the cameras posed with it are drawn at the screen's shape, with
// the game's vertical field of view, where the engine works the picture out
// at 4:3 and stretches it.
//
// Whatever the game writes to the camera inside that span (Max Payne 2's
// X_LevelRuntimeCamera::getCamera fills it from the level camera on every
// call) is taken as the new clean view, and the pose is put back on top of it.
//
// Where the game exports X_LevelRuntimeCamera (Max Payne 2), its room and
// portal walk is run with the head-posed view on the level camera's own
// position and rotation, which is what it reads.
//
// `lean` keeps the lean out of walls (lean.h); empty where the game has no
// line test the backend can ask.
namespace uht::maxfx::view {

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const game::Engine& engine,
             const uht::view::LeanQuery& lean, const std::optional<game::Widen>& widen);

}  // namespace uht::maxfx::view
