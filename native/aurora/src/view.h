// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the camera The Witcher draws the world from.
//
// The camera's draws (found::Camera::draws) build the projection and the view
// from the camera's own position and orientation each time they run. The pose
// goes into those two fields for a draw alone and the clean values go back as
// soon as it returns, so between draws the fields hold the camera the game
// placed. What a draw builds from them and keeps (a view matrix) has not been
// traced, and whether game code reads that back has not been seen in a run.
// The camera's projection, unprojection, mouse direction and hit check pose
// it as it was last drawn, so a point is projected to where it was drawn and
// a screen point picks what was drawn under it. A draw at another FOV than
// the game's (first person's, or the player's GameFov) has its lens written
// for the draw the same way, and for those reads.
namespace uht::aurora::view {

struct Setup {
    found::Found found;
    uht::view::LeanQuery lean;
    double collisionRadiusCm = 0;
};

// The profile's first person is drawn as given: the caller leaves it out
// when the player's model was not found.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// Switches first person on or off. From the hotkey thread.
void ToggleFirstPerson();

}  // namespace uht::aurora::view
