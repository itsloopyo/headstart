// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the camera KotOR draws the area from.
//
// The camera's draw (found::Camera::draw) builds the projection, the view and
// the cull's frustum from the camera's own position and orientation, then
// draws the scene. The pose goes into those two fields for the draw alone and
// the clean values go back as soon as it returns, so what is drawn and culled
// follows the head while the game's camera logic and movement read the camera
// the game placed. The camera's projection, unprojection and pick pose it as
// it was last drawn, so the HUD and the mouse match the picture.
namespace uht::odyssey::view {

struct Setup {
    found::Found found;
    uht::view::LeanQuery lean;
    double collisionRadiusCm = 0;
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// Switches first person on or off. From the hotkey thread.
void ToggleFirstPerson();

}  // namespace uht::odyssey::view
