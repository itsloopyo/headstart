// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/rendering/hud_frame.h>

#include "cry_game.h"

// Moves a reticle drawn by a Flash movie onto where the clean aim lands once the
// head has turned the picture off it, through the same call the game places it
// with (Prey's DanielleHUD reticlePosition; prey-headtracking
// src/PreyHeadTracking/utility/PreyHud.cpp). The game only places the reticle
// itself in controller free aim, so it is given back its own place whenever the
// head is centred or no pose is drawn.
namespace uht::cryreticle {

// `stage` is the profile's [flash_reticle] stage, in units of its fractions times
// its width and height.
void Install(std::uintptr_t moduleBase, const cry::FlashReticle& reticle, const ::cameraunlock::rendering::HudSpace& stage);

// On the thread that draws, with the game's own camera still in place.
void Place(const float clean[12], const float tracked[12], float fovRadians, float ratio);
void GiveBack();

// For every frame drawn, posed or not, with the drawn camera's width over height.
// The stage is laid over the screen and placed on through the picture, so the pose
// is held while the picture does not fill the game window.
void NoteShape(float ratio);

}  // namespace uht::cryreticle
