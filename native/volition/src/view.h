// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what a Volition game draws, never on the camera it plays
// with. Each frame the game's main thread updates the HUD, then sets up the
// frame's render views from the camera, then hands the frame to the render
// thread. For the length of each view's setup the camera holds the head-posed
// position and orientation, and the clean ones are back before the main
// thread goes on, so the aim, the physics and everything the next frame
// simulates read the clean camera. The reticle the HUD places is moved to
// where the clean aim shows on the drawn view.
namespace uht::volition::view {

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Found& found);

}  // namespace uht::volition::view
