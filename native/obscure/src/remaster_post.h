// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <exception>

#include <cameraunlock/logging/file_log.h>

#include "remaster_math.h"

// Effects drawn over the level once it is drawn and before the 2D goes on top.
// The level is drawn into a depth texture of ours (INTZ, which Direct3D 9 can
// read back), so a pass can tell how far away each pixel is.
namespace uht::obscure::remaster::post {

struct Atmosphere {
    // Distance in game units (centimetres) where the haze starts, and how
    // thick it gets per metre beyond that.
    float startCm = 300.0f;
    float densityPerMetre = 0.035f;
    // The haze's colour and how far it can cover a pixel (0..1).
    float r = 0.11f, g = 0.12f, b = 0.15f;
    float strength = 0.6f;
    // Dev: draws each pixel's distance instead (red repeats each metre,
    // green rises to 20 m, blue where the depth is still the cleared 1).
    bool showDistance = false;
};

// MinHook directly, not HookManager: its list of hooks is not safe to add to
// from the render thread while the backend thread adds to it.
void HookFromRenderThread(void* target, void* detour, void** original, const char* what);

// The game's render thread has nothing that catches, so a failure there is
// logged and ends the game rather than vanishing with it.
template <class F>
void OnRenderThread(const char* where, F&& f) {
    try {
        f();
    } catch (const std::exception& e) {
        ::cameraunlock::logging::Line("remaster: FATAL on the render thread in %s: %s", where, e.what());
        std::terminate();
    }
}

// Checks the device can read depth (INTZ) and builds the shader. Render thread.
void Start(IDirect3DDevice9* device, const Atmosphere& atmosphere);
// The level is about to be drawn: depth goes into our texture from here.
void LevelStarts();
// The level is drawn (the game's first depth clear after it, or the 2D if
// none comes first): the game's depth buffer goes back and the haze goes on.
// Once a frame, or once a pass of a split one; no haze when the level drew
// nothing.
void LevelDone();
// One player's pass of a split level is about to draw into `area` of the
// level's target, the viewport already set to it. A pass whose haze has not
// gone on gets it first, and this pass draws into our depth again, so each
// half gets its own haze over its own part of the window. A frame with no
// pass hazes the whole target.
void Pass(const Rect& area);
// Reset fails while anything in D3DPOOL_DEFAULT, a state block or a reference
// to the device's implicit depth buffer is still held, and the game then
// stops behind a message box (5AD36D). Ours go here, before each Reset; the
// next level's start makes them again.
void BeforeReset();
// The frame is being shown: the game's depth buffer goes back if the haze
// never went on, and the next frame can have its own.
void FrameShown();

#ifdef UHT_DEV_INPUT
// Changes the haze while the game runs, from any thread.
void Tune(const Atmosphere& atmosphere);
#endif

}  // namespace uht::obscure::remaster::post
