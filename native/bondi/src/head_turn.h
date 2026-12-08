// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "bondi_math.h"
#include "scan.h"

// Cole's head turns with the player's through the game's own look-at, the
// player's TB::HeadLookAtNode, which aims the head at a point in the world
// and turns the neck to it within the game's limits.
//
// Standing, the game aims it at a point a few metres along its camera's view;
// that point is carried round the eye as far as the head turns the drawn view
// for the node's update, and the game's own put back after it. Moving, the
// game lets its look go and stops updating the node, so while the head is
// turned the node is held on a point as far ahead of the drawn view instead,
// at a strength that grows with the turn, and given back to fade out the
// game's own way once the head comes back to the middle or tracking is held
// off (head_look.h).
namespace uht::bondi::head {

// Finds the player, its look-at node and the node's update, and hooks the
// update. Throws when any is missing.
void Start(const scan::Image& image);

// Each render frame: the clean and the drawn camera of a frame drawn with the
// head on, or nulls for one drawn without it.
void Frame(const Transform* clean, const Transform* drawn);

}  // namespace uht::bondi::head
