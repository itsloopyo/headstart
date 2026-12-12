// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "scan.h"

// L.A. Noire offers only display modes whose shape is one of seven aspect
// ratios (4:3, 5:4, 3:2, 16:10, 5:3, 16:9, 17:9), so a 21:9 or 32:9 monitor's
// own resolution is missing from its display options. It builds that list, and
// puts a saved resolution that is not in it back to 1280x720, before it has a
// window, which is before HeadStart comes in. So the missing modes are added
// to the finished list, and the one the player had chosen, which HeadStart
// keeps in a file of its own, is applied again the way the options page does.
namespace uht::bondi::display_modes {

// Finds the resolution setting and the game's mode list. Throws with what did
// not match. `chosenFile` is where the player's choice is kept.
void Find(const scan::Image& image, const std::wstring& chosenFile);

// Lets Frame work: every hook a change of resolution goes through is in.
void Arm();

// The game's main thread, before it draws a frame: adds the modes and puts the
// choice back on the first one after Arm, then keeps the choice.
void Frame();

}  // namespace uht::bondi::display_modes
