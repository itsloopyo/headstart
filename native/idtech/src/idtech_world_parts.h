// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstddef>

#include "idtech_world.h"

// What the parts of the render world's extras share (idtech_world.cpp holds
// it): the frame's view and where the clean aim lands in it, which every
// crosshair mover draws from.
namespace uht::idtech::world::parts {

// The longest name of a sprite or GUI read from the game.
inline constexpr std::size_t kNameMax = 64;
// An aim placed longer ago than this belongs to no frame being drawn.
inline constexpr ULONGLONG kAimStaleMs = 250;

// Where the clean aim lands in the drawn view, -1 to 1 across it, right and
// up positive; `shown` false while it is off the screen or no view was given.
// `at` is when it was last placed (GetTickCount64): a screen drawn while no
// view is (a load) is left where the game put it.
struct AimPlace {
    float x = 0, y = 0;
    bool shown = false;
    ULONGLONG at = 0;
};
AimPlace AimNow();
// The same, with the frame's view it was placed in, read in one step.
AimPlace AimNow(FrameView& view);
FrameView ViewNow();

// The aim is placed from the first NoteView after ArmAim, `distanceCm` down
// the clean aim where nothing nearer says where the shot lands. SetAim comes
// first; `d` outlives the hooks.
void SetAim(const Discovery& d, double distanceCm, double cmPerUnit);
const Discovery& AimDiscovery();
void ArmAim();
bool AimArmed();

#if defined(_WIN64)
// The idUi canvas crosshair (idtech_hud_canvas_x64.cpp) moved to where the
// aim just placed lands, or back where the game puts it when not `shown`.
// `pictureShape` is the drawn picture's width over its height. Does nothing
// until hud::InstallCanvas.
void PlaceCanvasCrosshair(float aimX, float aimY, bool shown, double pictureShape);
#endif

}  // namespace uht::idtech::world::parts
