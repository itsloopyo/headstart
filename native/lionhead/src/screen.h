// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// The game's screen at the desktop's resolution. After the first frame of the
// land the game's own mode switch is called with the desktop's size, the view
// is widened to fill it at the height it had, and what the game lays out by the
// screen's width is kept in shape. Nothing is written to the game's files or
// its saved settings.
namespace uht::lionhead::screen {

void Install(const found::Display& display);

// The world's draw has ended: the next flip ends a frame of the land.
void WorldDrawn();

// How many times wider than the game's own view the drawn one is; 1 until the
// screen is widened.
double Wide();

}  // namespace uht::lionhead::screen
