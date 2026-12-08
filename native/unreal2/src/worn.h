// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "frame.h"
#include "scene_frame.h"

// [[worn]]: actors the game places from the clean view (profile.h, Profile::worn)
// are moved and turned each posed frame to the same place in the drawn view.
namespace uht::ue2::worn {

// A posed frame: the actors drawn with the world.
void Place(const PosedView& view);
// A posed frame once its two-FOV scene node is built: the actors drawn in the
// held weapon's pass ([[worn]] pass = "weapon"). `keep` is the pass's
// scene::WeaponPass::keep when the pass was turned, and null when it was not.
void PlaceInWeaponPass(const PosedView& view, const scene::Mat4* keep);

// The controller's class or the level changed: every actor is found again,
// and none is taken as still where this backend put it.
void Forget();

}  // namespace uht::ue2::worn
