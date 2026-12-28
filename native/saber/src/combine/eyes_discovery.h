// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "x64/image.h"

namespace uht::saber::combine {

// All of these are RVAs and offsets, for SnowRunner.

// What has the game draw at another size.
struct SizeCode {
    unsigned apply = 0;   // (game): takes changed video settings up, once in each turn of the main loop
    unsigned remake = 0;  // (): makes the back buffer and all that is drawn into anew at the settings' size, and leaves the window
    unsigned settings = 0;  // a global that points at them
    unsigned mode = 0, width = 0;  // in them: 0 for a window, 1 borderless and 2 exclusive, and the window's two sizes
};

// What the picture gets that belongs to a camera's lens, or comes from the frame before.
struct EffectsCode {
    unsigned quality = 0;  // a global that points at the game's quality settings, which it reads as it draws
    unsigned motionBlur = 0, post = 0;  // in them, four bytes each. `post` 1 has the light of the sky on a lens with spots on it,
                                        // and 2 flares as well
    unsigned depthOfField = 0, filmGrain = 0;  // the same, one byte each
    unsigned vignette = 0;  // a member of the renderer, a float: how strong it is
};

// What drawing the world twice in a frame needs.
struct EyesCode {
    // (renderer, seconds since the last frame, two callbacks): draws the world from the live camera with all of its
    // effects, into the target bound. It calls the first callback once the HUD may be recorded, the second once the next
    // frame's update may start. Each is an object of 0x20 bytes that holds nothing where its last 8 are 0.
    unsigned scene = 0;

    // What temporal anti-aliasing keeps from frame to frame: a block of state, and members of the renderer that point
    // at its pictures. `kept` is the last frame's result and `keptDepth` its depth, from the end of one scene to the next.
    unsigned history = 0;
    unsigned kept = 0;
    unsigned keptDepth = 0;
    // Why the history was not found, with the three above 0.
    std::string noHistory;
};

// Finds each setting by its name in the game's own table of them, and the vignette in what puts the picture together, which
// the scene calls and which reads whether there is film grain.
bool FindEffectsCode(x64::ImageView image, const EyesCode& eyes, EffectsCode& out, std::string& reason);

// The function by which ui3D_CAMERA_MR, the HUD's camera, gets the combine::CAMERA that it puts markers on the screen by. 0,
// with `reason`, where it is not the only one that asks.
unsigned FindHudCamera(x64::ImageView image, std::string& reason);

// The size of the block at EyesCode::history, and where a picture of the engine's keeps its shader resource view.
inline constexpr unsigned kHistoryBytes = 0x228;
inline constexpr unsigned kPictureView = 0x18;

// The scene is the function that draws with both "PrintGUIBlur" and "LuminanceDownsample4XAndAdapt". False, with `reason`, when
// that is not one function; the history can be missing by itself.
bool FindEyesCode(x64::ImageView image, EyesCode& out, std::string& reason);

// The window is put to the settings' size by a function that falls back on 1280 x 720, and the two functions that have
// everything made anew do so through the same two pointers. The one of them that does not touch the window is `remake`.
bool FindSizeCode(x64::ImageView image, SizeCode& out, std::string& reason);

}  // namespace uht::saber::combine
