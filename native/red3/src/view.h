// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on REDengine 3's drawn camera.
//
// The game object's IViewportHook camera calculation (CR4Game's)
// fills the viewport's render camera from the camera director, which keeps
// its own copy of the result for the game (theCamera: aim, movement, the
// crossbow's throw position) before handing it over. Straight after the
// hook returns, the pose goes into that render camera alone and its matrices
// are rebuilt, so what is drawn and culled follows the head while the
// director's copy stays clean.
namespace uht::red3::view {

struct Setup {
    found::Found found;
    uht::view::LeanQuery lean;
    double collisionRadiusCm = 0;
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// Switches first person on or off. From the hotkey thread.
void ToggleFirstPerson();

}  // namespace uht::red3::view
