// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "frame.h"
#include "scene_frame.h"

// [reticle]: the game's own crosshair, moved each posed frame onto where the
// clean aim lands in the drawn view. A profile names one kind (profile.h,
// Reticle): an Extension window, a Canvas material or a clip of a gameswf
// movie.
namespace uht::ue2::reticle {

// What backend.cpp found for the profile's kind; the rest stay 0.
struct Hooks {
    std::uintptr_t canvasDrawTile = 0;        // material: Engine.dll's UCanvas::DrawTile
    std::uintptr_t windowConfigureChild = 0;  // window: Extension.dll's XWindow::ConfigureChild
    std::uintptr_t swfSetVariable = 0;        // flash_clip: gameswf's set_variable(path, value) (FindSwfSetVariable)
};

// Once, before any detour is in: what Install and the posed frames work with.
void Start(const Hooks& hooks);
// Detours what the profile's kind is moved through. The profile need not have a [reticle].
void Install();

// The start of every frame: nothing is moved until this frame is posed.
void Rest();
// The session failed: nothing is moved again, and a flash clip left off its
// place goes back where the movie places it.
void LetGo();
// A posed frame, for a profile with a [reticle] window or material.
void Place(const PosedView& view);
// A posed frame once its scene node is built, for a profile with a [reticle]
// flash_clip: `picture` is the half-field tangents of the world's projection
// in that node.
void PlaceFlash(const PosedView& view, const scene::Tangents& picture);
// The picture cannot be read: a flash clip left off its place goes back where the movie places it.
void PutBackFlash();
// A new level loads new objects: the canvas and the HUD movie are found again.
void LevelChanged();

#ifdef UHT_DEV_INPUT
// Dev builds: gameswf's set_variable, 0 when the profile's reticle is no flash clip.
std::uintptr_t DevSwfSetVariable();
#endif

}  // namespace uht::ue2::reticle
