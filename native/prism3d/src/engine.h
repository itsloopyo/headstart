// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// What two eyes need of Prism3D. The engine draws for a headset through a device object (eye_device.h) that the game makes
// for itself only when it is started for one. These are the places that hold such an object, found by the shape of the code
// that uses them, in Euro Truck Simulator 2 1.62.
namespace uht::prism3d {

struct Engine {
    // Where the addresses of these are kept: the game, the renderer, the headset's device and the cameras.
    std::uintptr_t game = 0, renderer = 0, device = 0, cameras = 0;

    // Of the game.
    std::uint32_t gameDevice = 0;
    std::uint32_t menus = 0;  // whether its menus are drawn for each eye too, a bool
    std::uint32_t driving = 0;  // whether its UI goes on a headset's panel as in the cab, a bool: a menu clears it only as it opens with a headset there
    std::uint32_t world = 0, screens = 0;  // the world, and how many screens stand in front of it instead: a pointer and an int
    std::uint32_t part = 0;       // which part of its picture the world is drawn on: across from and to, then up from the bottom to the top, floats
    std::uint32_t partIsOld = 0;  // has the game work that out again from its window, a bool
    std::uint32_t resizeIn = 0;    // frames until the game makes its pictures anew, an int; 0 is never
    std::uint32_t resizeSlot = 0;  // of its virtual functions, in bytes, the one that does

    // Of the renderer.
    std::uint32_t rendererDevice = 0;
    std::uint32_t eyes = 0;  // 1 once each eye is drawn by itself, an int
    std::uint32_t context = 0, contextDevice = 0;
    std::uintptr_t settle = 0;  // of the renderer: waits until the drawing thread is done with what it was given
    std::uint32_t wrapSlot = 0, d3dSlot = 0;

    // Of the cameras.
    std::uint32_t current = 0, borrowed = 0, borrowedCount = 0, count = 0;
    std::uintptr_t cameraAt = 0;

    // Of a camera: the field of view a headset gives it, in degrees across and up, and whether it has one.
    std::uint32_t across = 0, up = 0, held = 0;
    std::uint32_t ownAcross = 0, ownUp = 0;  // what it sees, worked out anew each frame
    std::uint32_t holdSlot = 0, letSlot = 0;

    // void(uint16_t* image, uint16_t next): lets go of the one and holds the other.
    std::uintptr_t assign = 0;
    // float(const void* variable), and the variable with how many degrees the panel of the UI spans.
    std::uintptr_t variable = 0, panel = 0;

    // Where the size that the UI is made for is kept, 1440 x 900 of its units. Its panel is made in that shape. Unsigned ints.
    std::uintptr_t uiWidth = 0, uiHeight = 0;

    // uintptr_t(void*): lays out the route adviser, in the middle of the screen for a headset. 0 where it was not found.
    std::uintptr_t adviser = 0;
};

// Throws std::runtime_error naming the part that is not there, or is there in two ways.
Engine FindEngine(const cameraunlock::memory::Memory& memory, const cameraunlock::memory::ModuleMap& module);

}  // namespace uht::prism3d
