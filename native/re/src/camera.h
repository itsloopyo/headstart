// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the primary camera. At the start of the BeginRendering stage
// the camera transform's world matrix takes the posed view, and when the stage
// is done it gets the game's own back, so the game aims, moves and fires from
// the view it set.
namespace uht::re::camera {

// Finds the methods the camera chain calls and hooks BeginRendering. Throws
// naming what is missing.
void Install(view::Trackers& trackers, const Config& config, const profile::Profile& game);

// Whether the profile's first-person view was built, after Install.
bool HasFirstPerson();
// Switches between the first-person view and the game's camera. Any thread.
void ToggleFirstPerson();
#ifdef UHT_DEV_INPUT
// Leaves the arm holding the light to the animation, or gives it back.
void SetArmOff(bool off);
void SayEyes();
#endif

}  // namespace uht::re::camera
