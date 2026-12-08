// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "creation_discovery.h"
#include "creation_profile.h"
#include "node_math.h"

// Nodes of the player's skeleton the head carries ([[follow]]): Starfield's
// helmet light hangs on p-AttachLight under the Camera bone. Each frame, after
// the view is placed, the node's local is set so it turns with the head by the
// player's LightMultiplier about the eye and takes the lean; the game's own local
// is kept beside the one written, as the camera's is. A follow of spot_light
// turns the world of the light the player carries instead, while it is a spot:
// Fallout 4's power armor headlamp, not its Pip-Boy light.
namespace uht::creation::follow {

// A node path starts from the PlayerCharacter member that alone points at a
// node of its first name, found by reading the members once the player has
// 3D; spot_light reads the PlayerCharacter member at `playerLight`, 0 where it
// was not found.
void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const Discovery& d, std::uint64_t playerLight,
             const std::vector<uht::profile::BasicFollow<profile::Path>>& follows, double multiplier);

// The clean camera and the one drawn, as the frame just placed them; called
// under the camera's own lock, every frame the camera is placed.
void Carry(const Transform& clean, const Transform& view);

}  // namespace uht::creation::follow
