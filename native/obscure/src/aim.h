// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// Aim in first person. A gun shoots along its vtable direction from its
// muzzle, or at the target its holder has locked (CItGun's fire).
// For a first-person player's gun the direction is turned onto what the
// player's look meets, yaw and pitch, walking or standing, and the shot is
// fired as if nothing were locked; the lock is put back after it. A bat swings where the character faces, so a
// first-person player's character faces the look's yaw while it stands still;
// once it walks, the game turns it to face the way it walks.
namespace uht::obscure::aim {

// The local player (0 or 1) whose character `human` (a CPlayerHuman) is; -1
// for none.
int PlayerOf(std::uintptr_t human);

// Player `player`'s character holds the aim button down: its next state is
// the one the aim button asks for (discover.cpp FindAim); false when that was
// not found. Any thread.
bool Aiming(int player);

// Puts the look into the guns' direction and their fire. MinHook initialised
// first.
void Install();

// After the game's update of `realPlayer` (a CRealPlayer) in first person,
// looking `yaw` radians about world Z from +X. Game thread.
void Face(std::uintptr_t realPlayer, int player, double yaw);

}  // namespace uht::obscure::aim
