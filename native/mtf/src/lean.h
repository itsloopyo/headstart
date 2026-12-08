// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "dti.h"
#include "image.h"
#include "pose_applier.h"
#include "profile.h"

// Keeps a lean out of the walls with the game's own check: the one the play
// camera pulls its eye in from a wall with (lean_find.h). The lean's sphere,
// [collision] radius_cm across, is let go from the clean eye along the lean
// with the filter the camera's own check was last given, so the eye stops
// where the game's camera would. That is the geometry the game keeps its
// camera out of: Resident Evil 5's camera filter stops at the room's back wall
// and ceiling but passes a wall the camera never comes near (a sweep through
// it from behind the player went on unchecked, 2026-11-06). The filter is learnt from the camera's call
// each frame (a hook on the check that reads it and calls on); until the
// camera has made one, the lean is not kept out of walls and the log says so.
namespace uht::mtf::lean {

// Finds the check, the collision system and sCollision::Node, and hooks the
// check. Throws when one is not found.
void Install(const image::Image& img, const dti::Registry& reg, const uht::profile::CollisionShared& collision);

// The query for the view's Compute. Game thread.
uht::view::LeanQuery Query();

}  // namespace uht::mtf::lean
