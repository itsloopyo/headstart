// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "pose_applier.h"
#include "profile.h"

namespace uht::four_a::view {

// Hooks the view builder, which puts the head pose on the camera block for the
// time the engine derives its view, view-projection and frustum from it and
// puts the game's own camera back after (on the Redux games the render
// camera's update, and the player's eye, which reads the block's rows and is
// handed the game's own camera), and the matrix narrowing and the
// transform row writer (where the build has one), which turn a followed
// object's transform after the engine writes it.
void Install(const Resolved& resolved, std::uintptr_t moduleBase, uht::view::Session& session, const profile::Profile& prof,
             double lightMultiplier);

}  // namespace uht::four_a::view
