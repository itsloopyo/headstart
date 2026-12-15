// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"
#include "fb_math.h"

// Keeps the small marks the game draws in the middle of the screen, its persistent dot among them, on what the shot
// hits. The gun's own sight is light in the world, which the view draws where it falls, and needs nothing. Each frame
// the view says how far the aim is from the middle of the picture it drew, and each mark's block (hud_math.h
// IsCentreMark) is drawn that far from where the game puts it.
namespace uht::frostbite::hud {

// `shape` is where the view's description holds the picture's shape (discover.h DiscoverShape). Throws when the
// function that draws the HUD cannot be hooked.
void Install(std::uintptr_t module, const found::BlockDraw& draw, std::uint32_t shape);
bool Installed();

// The frame whose view `desc` describes is drawn from `drawn` in place of `clean`. Called from the view setup.
void Frame(const std::uint8_t* desc, double fovY, const Camera& clean, const Camera& drawn);
// The frame is drawn from the game's own camera.
void Still();

}  // namespace uht::frostbite::hud
