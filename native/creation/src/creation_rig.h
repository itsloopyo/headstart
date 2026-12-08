// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "creation_discovery.h"

// Fallout 4's first-person skeleton carrying the lean across the aim while the
// sights are up (fallout-4-headtracking src/hooks/ads_lean.cpp): the arms, the
// held weapon, its projectile node and the eye node the first-person camera
// reads all hang off its root. The game has brought the skeleton's world
// transforms up to date by the time the camera updates, so the root's local
// and every node's world translation move together, and BSFlattenedBoneTree's
// flat table of bones with them (the arm skins read their bones from it).
namespace uht::creation::rig {

// What the carry reads beside the profile; false, with the reason logged,
// when the module has no BSFlattenedBoneTree or NiNode RTTI.
bool Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const Layout& layout, std::uint64_t rootAt, const std::string& state);

// The skeleton root to carry this frame: 0 while the camera's state class is
// not the profile's first-person one, before the player has one, and while
// the skeleton fails a check (logged).
std::uintptr_t Root(std::uintptr_t player, const std::string& cameraState);

// Puts `world` (game units, world axes) on `root`, replacing what the last
// carry put there while the root still holds it; a root the game has since
// rewritten takes the whole of it. A zero root forgets the last carry. False,
// with the reason logged, when the skeleton was left as it was.
bool Carry(std::uintptr_t root, const double world[3]);

}  // namespace uht::creation::rig
