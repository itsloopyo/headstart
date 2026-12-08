// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "frame.h"
#include "game.h"

// A light the player carries, turned with the head: each [[follow]] hooks the
// setter the game aims the light through every frame, and while the light is
// one of its classes, within reach of the eye and aimed along the clean view,
// turns the direction it is handed by the head's turn times the multiplier and
// moves its place with the lean.
namespace uht::exported::follow {

// Hooks each follow's setters from hook slot `firstSlot` on; each light turns
// LightMultiplier times the head's turn. A beam on the screen is hooked
// nowhere: the [view] hook places it.
int Install(const std::vector<BoundFollow>& follows, const frame::Map& map, int firstSlot);

// After the [view] hook's call drew the view at `drawn` for the clean
// `clean`: each beam on the screen (profile.h Follow screen_x) is moved to
// where the head's turn times the player's LightMultiplier puts it, on top
// of what the game wrote. View thread.
void PlaceScreen(const Runtime& rt, const Rot& clean, const Rot& drawn);

// The view drawn clean: each beam on the screen still holding what
// PlaceScreen wrote gets the game's own place back. View thread.
void ClearScreen(const Runtime& rt);

}  // namespace uht::exported::follow
