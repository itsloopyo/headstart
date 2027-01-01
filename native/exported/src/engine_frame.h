// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "game.h"

// Where a Chrome Engine 6 game draws a frame, and how the engine draws the same moment again. Its large
// screenshots are taken in pieces: move the render camera, draw the frame, turn the level's counters back, draw
// again. Two eyes are drawn the same way. All of it is read from the code of that loop, found by the name the
// engine gives its render job.
namespace uht::exported {

struct RepeatedFrame {
    // The engine object holds its levels as an array of pointers and a count.
    std::int64_t levels = 0, levelCount = 0;
    // In a level: the number of the frame its world and its UI were last drawn in, the shader values a pass writes
    // the camera into, and the first of its views as the render thread sees them.
    std::int64_t worldDrawn = 0, uiDrawn = 0, shaderValues = 0, views = 0;
    // In a view's own state (viewState past the view, through stateOf): a byte that is not 0 while the view is drawn.
    std::int64_t viewState = 0, active = 0;
    std::uintptr_t stateOf = 0;       // void* (viewState)
    std::uintptr_t nextActive = 0;    // view* (unused, view, true)
    std::uintptr_t cameraOf = 0;      // camera* (view), the render thread's copy on the render thread
    std::uintptr_t rebuildCamera = 0; // void (camera, false), the projection and what follows from it
    std::uintptr_t valuesOf = 0;      // values* (shader values, 1 the game's copy or 2 the render thread's)
    std::int64_t screenShift = 0;     // in a camera: three floats that shift the picture, 0 outside screenshots
};

// What `loop`, the function that calls `frame` for each piece of a screenshot, does around the call. Throws, saying
// what is not as expected.
RepeatedFrame ReadRepeatedFrame(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t loop,
                                std::uintptr_t frame);

// Where the engine's camera keeps its matrices, by row: world to camera, camera to world, projection, and the two together.
struct CameraMatrices {
    std::int64_t view = 0, world = 0, projection = 0, combined = 0;
};
// What an exported IBaseCamera getter adds to the engine's camera.
std::int64_t MatrixOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t getter);

struct EngineFrame {
    std::uintptr_t job = 0;    // void (job data), the render thread's, which calls `frame` once a frame
    std::uintptr_t frame = 0;  // void (engine, flags): everything between two presents. Flag 4 is the UI.
    std::uintptr_t loop = 0;
    RepeatedFrame repeat;
    CameraMatrices camera;
};

// Makes the levels ready for a second pass of the same frame, as the engine's screenshot loop does: their counters go
// back by one and the render thread's shader values are the game's again. Throws, with nothing changed, when a level's
// two copies are not alike. Left out of what the loop does: its Present, which empties the engine's dynamic vertex
// and index buffers, so two passes have to fit in one frame's; and the strings kept beside the shader values.
void TurnBack(const RepeatedFrame& r, std::uint8_t* engine);

// Moves a camera along its own x axis. The projection and frustum follow with rebuildCamera.
void MoveAside(const CameraMatrices& m, std::uint8_t* camera, float metres);

// Reads the code of functions the view hook detours, so it runs before view::Install. Throws Undiscovered when the
// game's code is not that of an engine this reads.
EngineFrame FindEngineFrame(const Game& game, const cameraunlock::memory::Memory& mem);

// The first filter reads colour A and writes B. The temporal filter that
// immediately follows reads B and the previous eye's history and writes A.
struct ColourPass {
    const void* motion = nullptr;
    const void* colour = nullptr;
    const void* third = nullptr;
    const void* output = nullptr;

    bool BlendsHistoryAfter(const ColourPass& previous) const {
        return motion && motion == previous.motion && colour == previous.output && output == previous.colour && third != previous.third;
    }
};

void StartEyes(const EngineFrame& frame, const std::wstring& settings);

}  // namespace uht::exported
