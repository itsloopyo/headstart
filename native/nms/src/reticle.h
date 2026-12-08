// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"

// The game's own crosshair, moved for the length of its draw and put back
// after: on foot onto where the clean aim crosses the drawn frame, in a ship
// each sight from where the game laid it out in the clean view to where the
// drawn view draws that direction. The crosshair is an NGui gui
// (UI\HUD\HUDCROSSHAIR.MXML); its RETICLE layer holds one group per weapon
// mode, and each visible group is moved by its visible DOT, NORMAL or NOSHOOT
// anchor, which keeps rings and indicators where the layout has them round it
// (no-mans-sky-headtracking src/camera/reticle.cpp RenderGuiDetour and
// Headstart's notes "Reticle lifetime and station dot").
namespace uht::nms::reticle {

// Hooks the toolkit's render and claims the one call that draws the crosshair.
void Install(const Crosshair& crosshair, std::uint32_t globals, std::uintptr_t moduleBase);

}  // namespace uht::nms::reticle
