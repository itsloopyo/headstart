// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "game.h"
#include "profile.h"

// The models the player holds up, by the name the game gives each, carried
// with the eye for the length of the scene's cull and draw, through the
// game's own SetMatrix: those a [[follow]] names turned with the head by
// LightMultiplier too, so the lights hung on them turn; those [held] carried
// names never turned, so they slide with the world as the head turns. The
// game's own matrix goes back after, so its update, the flashlight's own ray
// among it, never sees a moved model.
namespace uht::hpl::follow {

void Install(const std::vector<uht::profile::BasicFollow<profile::Path>>& follows, const std::vector<std::string>& carried);

// Why no held model turns with the head, or "" when the named models do.
std::string Off();

// Before the cull or the draw: moves each held model the profile names. A
// second Apply before Restore does nothing.
void Apply(const game::CameraPose& clean, const game::CameraPose& drawn);
// After it: gives each moved model its own matrix back.
void Restore();

}  // namespace uht::hpl::follow
