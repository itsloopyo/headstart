// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "creation_code.h"
#include "creation_discovery.h"

// 3D and VR: the function that draws the player's view of the world is called twice in a frame, with the camera where each
// eye is. The game has moved the world on by then and draws its menus afterwards, so both happen once, and the menus go
// into a layer of their own (stereo::SplitD3D11). Nothing of the game is hooked until the player has 3D or VR on.
namespace uht::creation::eyes {

// Once per process. `screenUnits` is how far off, in the game's units, what sits on the screen is.
void Install(const Layout& layout, Orientation orientation, const code::EyePasses& passes, std::uintptr_t base, double screenUnits,
             const std::wstring& settingsFile);

}  // namespace uht::creation::eyes
