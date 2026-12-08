// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "frame.h"

// [[follow]]: a light the game aims from script by the player's own rotation
// (Deus Ex's AugLight traces along Player.ViewRotation in its Tick) is turned
// with the head. While the profile's hook function runs through ProcessEvent,
// the rotator it aims by is turned by the light multiplier times the turn the
// head pose gave the view, and put back after, so nothing else reads it turned.
namespace uht::ue2::follow {

// Once, before the first frame: the light multiplier in force, which the
// detour's log line names.
void Start(double lightMultiplier);

// Each posed frame, with the view's clean and drawn rotations: where each
// follow's rotator is now, for the hook to turn. ProcessEvent is detoured on
// the first, from the vtable of the LevelInfo, an actor like the lights a hook
// aims; calls are matched by the function's name and the object's class chain,
// read straight from the objects.
void Track(const FRotator& clean, const FRotator& drawn);

// Stops every turn until a posed frame tracks again.
void Rest();

}  // namespace uht::ue2::follow
