// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "pose.h"
#include "rw_profile.h"

// Turns the player's own head (the profile's [head] frames, or its bones in a
// skinned ped's RpHAnimHierarchy) with the head pose, on the game's thread:
// after the game has animated it and before the camera draws it, and back
// after the camera ends its update.
namespace uht::rw::head {

void Install(const profile::Profile& p);

// Turns the head by `pose` (its yaw, pitch and roll); nothing without a [head].
void Turn(const pose::HeadPose& pose);

// Puts back what Turn wrote, where it still holds what was written.
void Restore();

}  // namespace uht::rw::head
