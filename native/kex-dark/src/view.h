// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "config.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what the remaster draws, never on the camera it plays
// with. The render client draws the world from the player's camera once a
// frame; for the length of that call the camera holds the head-posed eye and
// angles, and the clean ones are back before anything else reads it. The view
// setup, the cull and every object drawn read the camera inside the call, so
// they see what is drawn. The frob pick is scored inside the call too, against
// a point on the screen, and for the posed render that point is where the
// clean aim shows on it.
namespace uht::kexdark::view {

// `lean` keeps a lean out of the level's walls; a null query leaves it as the
// tracker asks.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean);

// Why the crosshair is not moved: its overlay, the raycast the aim is traced
// with, or the 3D library's view it is put on the screen with, was not found.
// "" when it is moved.
std::string CrosshairOff();

}  // namespace uht::kexdark::view
