// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.h"

// The game's crosshair HUD item, moved onto where the clean aim lands in the
// turned frame. It is found by its class's RTTI name in the game modules and
// the one object of that class their data reaches; its centre is the only pair
// of floats on it holding ((width - 1) / 2, (height - 1) / 2), which the game
// writes whenever the screen size changes, so no member offset is carried.
// After fear-headtracking src/crosshair.cpp.
namespace uht::lithtech::reticle {

// Starts looking for the item off the render thread: the module scan reads the
// whole game code, and the HUD may not exist yet.
void Install(const std::vector<Module>& gameModules, const std::string& className);

// Puts the centre at pixel (x, y) of a `width` x `height` target. Game thread.
void Place(float x, float y, std::uint32_t width, std::uint32_t height);
// Puts back what the game wrote, if the last write is still there. Game thread.
void Restore();
// While the pose is held for an item with no single centre, looks for it again on a
// `width` x `height` target. Game thread.
void FindCentreAgain(std::uint32_t width, std::uint32_t height);

}  // namespace uht::lithtech::reticle
