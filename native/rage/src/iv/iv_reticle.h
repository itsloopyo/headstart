// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "iv_game.h"

// GTA IV's crosshair, moved to where the clean aim lands in the drawn view.
// The HUD's crosshair update asks one getter (iv_discovery.h FindReticlePoint)
// where the active aim camera puts the reticle, a screen point 0 to 1 from the
// top left, and lays the crosshair's parts there. The head pose is put only on
// the game viewport's camera (iv_view.h), never on the aim camera the point
// comes from, so the detour traces the clean aim through that point with the
// game's own line test, ignoring the player, and hands the HUD where that hit
// is seen from the drawn eye. The HUD update makes line tests of its own (RVA
// 0x1c9948 calls one), so one more from the getter runs where the game already
// runs them. A lock-on reticle is projected through the game viewport, which
// already draws the head pose, so it is left alone.
namespace uht::rage::iv::reticle {

struct Place {
    std::uintptr_t point = 0;      // iv_discovery.h FindReticlePoint
    Test lineTest;                 // iv_game.h
    std::uintptr_t playerPed = 0;  // iv_discovery.h FindPlayerPed
};

// `distanceM` is how far the clean aim is traced, and where the reticle is
// taken to land when the trace hits nothing; `lineFlags` what the trace hits
// (the profile's [reticle]).
void Install(const Place& place, double distanceM, std::uint32_t lineFlags);

// Max Payne 3's crosshair, a UI element the game's layout puts at the screen
// centre each frame (iv_discovery.h FindCrosshairLayout). The layout is the
// same function for every element, so the detour lets it run and then, for the
// element whose vtable is the crosshair's only, traces the clean aim through
// the place the layout gave it and writes over that place where the hit is seen
// from the drawn eye, before anything reads it.
struct LayoutPlace {
    std::uintptr_t layout = 0;
    std::uintptr_t vtable = 0;  // the UICrosshair class's (iv_discovery.h FindVtable)
    std::uint32_t across = 0;
    std::uint32_t down = 0;
    Test lineTest;
    std::uintptr_t playerPed = 0;
};
void InstallLayout(const LayoutPlace& place, double distanceM, std::uint32_t lineFlags);

}  // namespace uht::rage::iv::reticle
