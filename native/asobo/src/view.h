// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the Asobo engine's drawn camera.
//
// Once a frame the viewport's draw setup works the camera's view matrix out
// from its world matrix, then the frustum, the projection and the copies the
// renderer culls, shades and draws with. The pose goes onto the camera's world
// matrix just before that view matrix is worked out, so all of them follow the
// head, and the clean world and view matrices are put back as soon as the
// setup returns, so the game's own reads of the camera (aim, movement) stay
// clean.
namespace uht::asobo::view {

struct Setup {
    found::Found found;
    // The running image and its RTTI, kept for the life of the game.
    const cameraunlock::memory::pe::Image* image = nullptr;
    const cameraunlock::memory::pe::Rtti* rtti = nullptr;
};

// Also holds the pose off outside gameplay: by the game's flow (flow.h) and by
// the state of the character the player moves (player.h).
// The profile's first person is drawn when it is set and the skeleton was found.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// Switches first person on or off: the hotkey's handler.
void ToggleFirstPerson();

}  // namespace uht::asobo::view
