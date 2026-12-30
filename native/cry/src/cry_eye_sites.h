// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "cry_code.h"

// Where a CryEngine renderer of Kingdom Come: Deliverance II's kind has what a second drawing of the world takes: the
// function that draws the world, a view and a pipeline of its own for it, and a picture to draw into. None of it is
// known by a fixed address. Each is found by a name the engine gives itself or by the shape of its code, and the offsets the
// backend reads fields at are part of those shapes, so a build that moved one is not taken for this one. Two are not: how much
// of a screen and of the effects manager is copied, and the count at +0x8 of a view.
namespace uht::cry::eye_sites {

// Addresses in the loaded module, but for the slots, which are byte offsets in the renderer's vtable.
struct Sites {
    std::uintptr_t drawWorld = 0;     // (3D engine, pass, name)
    std::uintptr_t makePass = 0;      // (out pass, const pipeline key*, camera, flags, null, 16 bytes) -> pass
    std::uintptr_t renderer = 0;      // global: a pointer to it
    std::uintptr_t giveOutput = 0;    // (view, shared pointer to an output, which it lets go of)
    std::uintptr_t copyShared = 0;    // (out, from)
    std::uintptr_t lookAtOutput = 0;  // (view): its size and viewport, from its output
    std::uintptr_t sizeView = 0;      // (view, width, height)
    std::uintptr_t viewport = 0;      // (view, viewport)
    std::uintptr_t drawView = 0;      // (renderer, view), on the thread that draws
    std::uintptr_t step = 0;          // (renderer): on to the next frame's object data
    std::uintptr_t keepDrawn = 0;     // (the 3D engine's draw data, frame): lets go of what was drawn three frames before
    std::uintptr_t askScreen = 0;     // (stage, variables): a stage that asks its view's output for the screen
    std::uintptr_t makeEffects = 0;   // (stage): adds a pipeline's post effects to the one list there is
    std::uintptr_t effectsOwner = 0;  // global: a pointer to what has that list
    std::uintptr_t culls = 0;         // (3D engine): whether what stands behind something is left out
    // Where the code of the bounced light names those two, in pairs. The last four bytes of an instruction each.
    std::array<std::array<std::uintptr_t, 2>, 3> lightReads{};
    std::uintptr_t askedToWait = 0;  // where the scene's drawing goes on from asking `culls`, to wait for its jobs if it does
    std::uintptr_t jobs = 0;         // global: a pointer to the job manager, which waits for a state at +0x18
    std::uintptr_t objects = 0;      // global: a pointer to what has the state of the jobs that draw characters, at +0xAC0
    std::uintptr_t addFog = 0;        // (view, 4 floats, pass) -> the place of that fog in the view's list, from 1
    std::uintptr_t fogOf = 0;         // (view, place, out 4 floats), on the thread that draws
    std::uintptr_t screenOf = 0;      // (renderer) -> the screen it draws for
    std::uintptr_t resize = 0;        // (pipeline, width, height): all of its stages
    std::uintptr_t upscales = 0;      // (upscaler, its settings, out across, out down): how large it makes a picture and what of
    std::uintptr_t beginPipeline = 0;  // (renderer, colour, const pipeline key*): what a frame begins with, for one pipeline
    // Globals: how large the world is drawn. The light bounced off the world reads these and not the size of its pipeline.
    std::uintptr_t drawnWidth = 0, drawnHeight = 0;
    std::uintptr_t lightDone = 0;     // global: the frame that the bounced light was last worked out in
    std::uintptr_t copyCamera = 0;    // (camera to construct, camera)
    std::uintptr_t assignCamera = 0;  // (camera, camera)
    std::uintptr_t makeTexture = 0;   // (name, width, height, 1, flags, const clear*, format) -> texture
    std::uintptr_t makeOutput = 0;    // (out shared pointer, texture*, clear flags*, colour, depth*, reverse*)
    std::uint32_t newPipeline = 0, sizePipeline = 0, pipelineOf = 0;
};

// Throws std::runtime_error naming the first that is not there.
Sites Find(const Module& m);

// What draws a Flash movie: the game's HUD, and what it lays over the whole screen.
struct MovieSites {
    static constexpr std::size_t kPlayer = 0x8;       // how far into its player the object is that the renderer draws a movie by
    static constexpr std::uint32_t kPathSlot = 0x1D0;  // (player) -> the path of its file
    static constexpr std::size_t kOutput = 0x418;     // of a playback: a shared pointer to the output it draws into, or null for the screen
    std::uintptr_t draw = 0;   // (that object, which eye: 0 for none), on the thread that draws
    std::uintptr_t begin = 0;  // (playback, colour, viewport: 4 ints, whether it is cut, what to, the movie's edges): opens its output
};

// Throws the same.
MovieSites FindMovies(const Module& m);

// One line for each, as RVAs.
std::vector<std::string> Describe(const Sites& s, std::uintptr_t base);

// The one place in the code that `shape` ("0F B6 ? 05", ? for any byte) fits. Throws the same, for none or for several.
std::uintptr_t Only(const Module& m, const char* shape, const char* what);

}  // namespace uht::cry::eye_sites
