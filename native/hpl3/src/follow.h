// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "discovery.h"
#include "frame.h"
#include "profile.h"

// Lights carried near the eye (a lantern, a torch) that turn with the head,
// further than it by the profile's multiplier, for the length of the viewport's
// draw. Each turns in place: the beam swings, the light stays where the game
// put it. The game's own local matrix goes back after the draw, so the next
// tick's script alignment starts from what it left.
namespace uht::hpl3::follow {

// Throws when the game does not register what lights are read and moved with.
void Install(const Discovery& found, const std::vector<profile::BasicFollow<Path>>& follows, double multiplier);

// Before the draw: turns every matching light within reach of `clean`'s eye.
void Apply(std::uintptr_t map, const CameraPose& clean, const CameraPose& drawn);
// After the draw: gives each turned light its own matrix back.
void Restore();

}  // namespace uht::hpl3::follow
