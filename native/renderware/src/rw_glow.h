// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "rw_profile.h"
#include "rw_types.h"

// A light's glow the game draws as a 2D sprite sized as a fraction of the
// screen ([glow], Manhunt's street lights, whose glows are the haze over its
// streets). The sprite is a sheet square to the view at the light's distance,
// so it cuts the street and the buildings along a line that swings with the
// view, a wall of fog that tilted with every nod; and a fraction of a wide
// screen is a wider piece of the world than of the 4:3 one it was made for.
//
// While the view is posed or widened, the sprite is drawn as a sheet that
// stands in the world instead, facing the eye, at the size the game gives it
// on its own 4:3 screen. The game still decides whether and how brightly it is
// drawn: its own code runs with a camera looking straight at the light, and
// the backend draws the sprite it asks for.
namespace uht::rw::glow {

// Hooks the game's glow. Everything it names was found.
void Start(const profile::Glow& glow, const std::string& device);

// The scene camera begins its update posed or widened, or not (`on`); `game`
// is the view window the game gave it. Render thread.
void Frame(bool on, const V2& game);

}  // namespace uht::rw::glow
