// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "discover.h"
#include "profile.h"
#include "view_types.h"
#include "volition_math.h"

// First person: the frame drawn from the local player's head bone, looking
// where the game's camera looks, on a key that swoops between the two. Only
// the render cameras move (view.h); the camera block the game aims and plays
// with stays its own.
namespace uht::ctg::fp {

// `strafe` is the game's strafe, or nothing when it was not found: the character then turns to where it moves.
void Install(const found::Player& player, const std::optional<found::Strafe>& strafe, const found::Found& found,
             const profile::FirstPerson& firstPerson);
bool Installed();

// For each kept camera, before the head pose: moves `location` and `rotation`
// (the shared frame) to the eye, or along the swoop, and returns true when the
// frame is not drawn from the game's camera. `clean` and `position` are the
// render camera as the copy wrote it; `held` is why the pose is held off, ""
// when it is not, and a hold hands the view back to the game's camera at once.
// Called under the view's lock only.
bool Frame(const volition::Basis& clean, const volition::V3& position, double fov, const std::string& held, Vec3& location, Rot& rotation);

// On the game's window thread, sets or clears the game's strafe as first person last asked; elsewhere nothing.
// Called for every kept camera, under the view's lock.
void HoldStrafe();

// Stops holding anything in the game for good: the game's calls pass through as they are made. For a backend that
// has stopped drawing.
void Release();

// The first-person key.
void Toggle();

}  // namespace uht::ctg::fp
