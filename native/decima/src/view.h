// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the Decima engine's drawn camera.
//
// Each frame, after the game's update of a camera's render copy
// (CameraEntityRep, discover.h), the copy of the camera the local player's
// camera stack has on top gets the head pose on its transform. The entity is
// never written, so whatever the game reads from it stays clean; the clean
// view the pose is made from is what the game last wrote into the copy.
namespace uht::decima::view {

struct Setup {
    found::Found found;
    // The running image, kept for the life of the game.
    const cameraunlock::memory::pe::Image* image = nullptr;
};

// Also holds the pose off outside play: any camera but the player's
// third-person one (a cutscene's, death's, a flyover's) and the player's
// character dead.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// FirstPersonKey: switches first person, the game's own subjective camera held on, on or off. It gives way whenever
// the pose is held (another camera drawn, the character dead) and when there is no player, and comes back after.
void ToggleFirstPerson();

}  // namespace uht::decima::view
