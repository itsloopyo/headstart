// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "creation_discovery.h"
#include "creation_profile.h"
#include "node_math.h"

// [head]: the player's own head bone, in the third-person skeleton the player
// reference has loaded (or, for a layout with no loaded 3D, Starfield's, below
// the one PlayerCharacter member holding a node it hangs under), turns with
// the tracked head, so the body seen in third person, in its shadow and by a
// mirror looks where the player looks. Each
// frame the camera is placed, the bone's local is set so its world takes the
// head's turn about its own origin, and the worlds below it are composed again
// at once, since the game has already brought the skeleton up to date this
// frame. The game's own local is kept beside the one written, as the camera's is.
namespace uht::creation::head {

void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const Discovery& d, const profile::Head& cfg);

// The clean camera and the one drawn; called under the camera's own lock.
void Turn(const Transform& clean, const Transform& view);

}  // namespace uht::creation::head
