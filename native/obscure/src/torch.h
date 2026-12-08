// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "pose.h"
#include "zoe.h"

// A carried flashlight's beam turned with its player's head, by the player's
// LightMultiplier times the head's turn, so the beam leads the eyes. In first
// person the beam starts from the player's own look, else from where the game
// points it (the torch model's Z axis, CItWeapon's direction).
namespace uht::obscure::torch {

// Puts the turn into the flashlights' beam direction (their vtable's +0xC8),
// which the game points the beam's spot light and aims the stun along.
void Install(double multiplier);

// `base` (unit, game frame) turned by the head pose's rotation times `multiplier`.
V3 Turned(const V3& base, const pose::HeadPose& head, double multiplier, bool worldSpaceYaw);

}  // namespace uht::obscure::torch
