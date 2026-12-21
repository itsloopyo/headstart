// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "profile.h"

// Moves the game's own crosshair onto the aim. An HPL3 game draws its
// crosshair at the middle of the HUD, which marks what the interaction ray is
// on only while the drawn view is the aim; once the head turns or leans the
// view, the mark has to go where the ray lands in the picture. A sprite drawn
// through cImGui::DrawGfx is told apart by its file against the profile's
// [reticle] sprites, and drawn shifted. SOMA draws its
// crosshair through the older GUI instead, cGuiSet::DrawGfx on the game HUD
// with its middle at the HUD's middle; a [reticle] with centred_gui moves that
// element.
// After amnesia-rebirth-headtracking src/crosshair_hook.cpp.
namespace uht::hpl3::reticle {

// Detours what the game draws its crosshair with. When the game does not register it, or a
// detour cannot be placed, the crosshair stays where the game draws it and
// uht::hold::Missing says why. Whether it is in.
bool Install(const Discovery& found, const Reticle& reticle, std::uintptr_t moduleBase);

// From the view hook, each frame the head pose is drawn: where the aim lands, in
// the drawn frame's -1 to 1 coordinates (x right, y up).
void Place(double x, double y);
// The aim lies off the drawn picture: the crosshair is not drawn at all.
void Hide();
// The view is the aim: the crosshair is drawn where the game puts it.
void Leave();

}  // namespace uht::hpl3::reticle
