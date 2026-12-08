// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "dunia_light_discovery.h"

// Turns the player's flashlight with the head, by `multiplier` (the player's
// LightMultiplier) of the head's turn, so the beam leads the eyes. The light entity's world matrix is turned
// as the engine sets it; the game's own camera and aim are untouched.
namespace uht::dunialight {

void Install(const dunia::light::Headlight& found, double multiplier);

// The player's view as the game made it and as it is drawn, each as world
// rows right, forward, up (w unused). Called once per view the head pose is
// computed for.
void NoteView(const float (&clean)[3][4], const float (&drawn)[3][4]);

}  // namespace uht::dunialight
