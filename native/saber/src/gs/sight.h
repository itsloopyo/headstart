// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "vr/vr_math.h"
#include "x64/image.h"

// How the gs engine (RoadCraft) puts a point of the world on the screen, which its HUD places its marks by, and how it
// finds what of the world is under a point of the screen.
namespace uht::saber::gs {

struct SightCode {
    unsigned toScreen = 0;                   // bool ToScreen(camera, const float world[3], float screen[2])
    std::array<unsigned, 2> fromScreen{};    // FromScreen(camera, float x, float y, float world[3]): a way to look, and a place
    // In the camera, as the engine works them out from its lens: the window that it looks through, on the near plane, and
    // the pixels to a unit of that.
    unsigned nearPlane = 0, left = 0, bottom = 0, tall = 0, scaleX = 0, scaleY = 0;
    unsigned width = 0, height = 0;          // of the screen
    // The HUD's marks see through an object that keeps the camera it follows at `followed`. Follow(object) gets that anew each time
    // before they are placed, and all that the object is then asked for it reads from there.
    unsigned follow = 0, followed = 0;
    unsigned corners = 0;  // in the camera: the window's four, from the lower left one round by the lower right, two floats each
    std::string error;
};

// All or nothing: false leaves `result` empty but for `error`.
bool DiscoverSight(x64::ImageView image, SightCode& result);

// Has a copy of a camera look through a window that ends at `edges`.
void LookThrough(std::uint8_t* camera, const SightCode& code, const vr::Edges& edges);

}  // namespace uht::saber::gs
