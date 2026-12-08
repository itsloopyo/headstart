// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "markers_logic.h"
#include "profile.h"

// What the HUD pins to the world, kept on it under the drawn view (the
// profile's [markers] drawn_view_for).
//
// The game's scripts place interaction prompts, name tags, speech and enemy
// bars by asking the camera director where a world position is on the screen
// (CCameraDirector.WorldVectorToViewRatio). The director answers from a
// matrix of its own, and the owner saw the prompts stay put on the screen
// under a head turn, so the drawn pose does not reach it. The same native
// serves the scripts that choose a target, which must keep the game's camera.
//
// While one of the script functions the profile names is the caller, and
// none of the profile's game_camera_inside functions is running above it, the
// position is swapped for the one the game's camera sees where the drawn view
// sees the real one (markers_logic.h), before the director projects it. Every
// other caller gets the game's own answer.
namespace uht::red3::markers {

// Hooks the native and the projection it calls.
void Install(const found::Markers& markers, const found::Player& player, const profile::Markers& profile);

// From the camera calculation: the game's camera and the view drawn from it
// this frame.
void Drawn(const Camera& clean, const Camera& drawn);

// From the camera calculation, when the frame is drawn as the game made it.
void NotPosed();

}  // namespace uht::red3::markers
