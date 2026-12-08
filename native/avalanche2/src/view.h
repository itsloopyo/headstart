// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on Just Cause 2's drawn camera.
//
// NGraphicsEngine::CCamera's update builds the view matrix from the camera's
// transform, then copies both to the block the rest of the game reads. For the
// manager's main camera the pose goes into the transform just before the
// update, so the view matrix that is drawn and culled from follows the head.
// After it the transform's copy and its rotation go back to the game's; its
// position keeps the posed eye until the game next moves the camera, because
// the renderer's copy of the camera takes the eye from there.
namespace uht::avalanche2::view {

struct Setup {
    found::Found found;
    uht::view::LeanQuery lean;
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// Switches first person on or off. From the hotkey thread.
void ToggleFirstPerson();

}  // namespace uht::avalanche2::view
