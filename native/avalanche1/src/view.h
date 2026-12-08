// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "profile.h"
#include "trackers.h"

// The head pose on Just Cause's main camera, and the first person drawn from
// Rico's head.
//
// The camera's matrix update (discover.h Camera) builds the view, the
// view-projection and the frustum's planes from the camera's transform. For
// the camera manager's main camera, while it is the camera the game draws
// from, the pose goes into the transform just before the update and the clean
// transform goes back just after it. So what is drawn and culled follows the
// head, while everything that reads the camera's transform afterwards (the
// game reads it back through the camera's getter straight after updating it)
// reads the game's own. A near plane first person draws at stays in the camera
// until the next update, since later passes build their depth from it.
namespace uht::avalanche1::view {

struct Setup {
    found::Found found;
};

// `profile.firstPerson` is drawn only when the parts it needs were found;
// the backend clears it otherwise.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// Switches first person on or off; the camera swoops between the game's view
// and the eye. Nothing without a first person.
void ToggleFirstPerson();

}  // namespace uht::avalanche1::view
