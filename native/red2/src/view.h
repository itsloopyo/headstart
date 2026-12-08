// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on The Witcher 2's drawn camera.
//
// The game object's IViewportHook calculation (CGame's) fills the viewport's
// render camera from the active CCameraComponent, which keeps its own pose
// for the game (theCamera: aim, movement, the throw marker's trace). Straight
// after the calculation returns, the pose goes into that render camera alone
// through its setter, which rebuilds its matrices, so what is drawn and
// culled follows the head while the component stays clean.
namespace uht::red2::view {

struct Setup {
    found::Found found;
    uht::view::LeanQuery lean;
    double collisionRadiusCm = 0;
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// Switches first person on or off. From the hotkey thread.
void ToggleFirstPerson();

}  // namespace uht::red2::view
