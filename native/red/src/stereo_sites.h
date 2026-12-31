// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "image.h"

// Where the engine's own way of drawing two eyes from one frame is, found by the shape of its code. The game has it for
// 3D screens that come with software of their own, which it asks whether one is there and where the player's eyes are.
namespace uht::red::stereo_sites {

// RVAs all.
struct Asked {
    std::uint32_t at = 0, no = 0;
};

struct Sites {
    // A byte each: the second is whether the game draws in stereo, read in place of the player's setting while the
    // first is set.
    std::uint32_t overridden = 0, stereo = 0;
    std::uint32_t renderer = 0;  // a pointer to it
    // Where the frame asks that software whether its screen runs, and where it goes on after a yes.
    std::uint32_t asksScreen = 0, screenYes = 0;
    // The same for the eyes' places.
    std::uint32_t asksEyes = 0, eyesTold = 0;
    // A byte: the frame is not handed to that software.
    std::uint32_t keepsFrame = 0;
    // Where the frame generation of NVIDIA and Intel is each told every frame whether to run, and where that goes on
    // when it is not to.
    std::array<Asked, 2> frames;
    std::uint32_t viewBits = 0;    // (renderer, out, view, scene) -> out: what the view is drawn with
    std::uint32_t eyePair = 0;     // (camera, params): makes the camera its two eyes
    std::uint32_t update = 0;      // (camera): its matrices, from its place, field of view and lens
    std::uint32_t place = 0;       // (camera, fixed point position, quaternion)
    // Inside the step that composes the HUD: where it asks whether that is once for each eye, where it goes on when
    // it is not, and where it has drawn all of it.
    std::uint32_t hudAsks = 0, hudOnce = 0, hudDone = 0;
    std::uint32_t textures = 0;    // a pointer to the table of them
    std::uint32_t heldLens = 0;    // (lens, camera): gives a copy of the frame's camera the lens for what is held
    // (interface, out, world) -> out: that place on the picture, -1 to 1 from the bottom left. The second is the same for
    // the left eye, of a frame that has two.
    std::uint32_t onScreen = 0, onScreenOfEye = 0;
    std::uint32_t outputSize = 0;  // (output): applies what the output is wanted to be, once a frame
    // Inside of that: it reads how large the window is to be into r11d and r10d, and has read it.
    std::uint32_t windowAsks = 0, windowTold = 0;
};

// The one place in .text that `shape` ("0F B6 ? 05", ? for any byte) fits. Throws std::runtime_error naming `what` when
// there is none, or more than one.
std::uint32_t Only(const image::Image& image, std::string_view shape, const char* what);

// The foliage chooses what plants there are to draw in a job of its own, by a camera it asks the frame's for.
struct Foliage {
    std::uint32_t place = 0;  // as Sites::place
    std::uint32_t told = 0;   // where the job goes on once the params builder has made it that camera
};
Foliage FindFoliage(const image::Image& image);

std::array<Asked, 2> FrameGeneration(const image::Image& image);

// (camera): makes a copy of a camera with eyes into one that sees what both do, for choosing what is drawn. Apart from Find,
// as 3D and VR go on without it.
std::uint32_t FindCullPair(const image::Image& image);

// Where the step that works out how far still things moved across the picture has just made the matrix it does that by. Apart
// from Find for the same reason.
std::uint32_t FindStillMoved(const image::Image& image);

// Where the step that darkens corners and creases has the frame's lens and each eye's, before it hands them to the graphics card.
// Apart from Find for the same reason.
std::uint32_t FindShaded(const image::Image& image);

// Throws std::runtime_error naming the first that is not as it was.
Sites Find(const image::Image& image);

}  // namespace uht::red::stereo_sites
