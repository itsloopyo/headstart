// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "rw_profile.h"
#include "trackers.h"

// A game that draws from an RwFrame of its own, which it sets from its camera
// once a frame inside the draw ([camera] frame, Bully): the pose goes on that
// frame when [render] pose_after returns and comes off when [render]
// put_back_after returns. The game's [[camera_copy]] matrices (the inverse its
// culling reads) and the [reticle] crosshair move with it and go back with it,
// so put_back_after must return after the game has culled and drawn its HUD.
namespace uht::rw::frame_view {

// Hooks both functions, and [first_person] hide_after with a [first_person].
// Throws when a hook cannot go in.
void Install(uht::view::Trackers& trackers, const Config& config, profile::Profile profile);

// Switches between first person and the game's camera (FirstPersonKey); the
// camera swoops between them. Any thread; only with a [first_person].
void FlipFirstPerson();

}  // namespace uht::rw::frame_view
