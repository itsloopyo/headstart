// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "creation_code.h"
#include "creation_profile.h"
#include <cameraunlock/memory/memory_view.h>

// Starfield's ship aim circle, its crosshair on foot and a scope's full-screen
// overlay, clips of a menu's
// Scaleform movie, kept on the clean aim as the head turns the view: the clip
// is offset only while the movie captures its frame for the renderer and put
// back straight after, so the movie's own script, which places the small
// steering reticle inside the circle from where the circle is, never sees the
// offset (starfield-headtracking src/ui/stock_reticle.cpp CaptureHudMovies).
namespace uht::creation::ship_reticle {

// Finds the menu's and Scaleform's classes by RTTI, the menu's movie and the
// movie's root as the members holding objects of those classes, and detours
// the menu's per-frame virtual and the movie's capture. Throws with the reason
// when a class or slot is not there. `release` frees a Scaleform value that
// holds a reference (creation_code.h FindValueRelease). `ship`: the clip
// follows the ship's shots ([ship_reticle]), else the player camera's clean
// forward ([hud_reticle], [scope_reticle]). `overlay`: the clip covers the
// view ([scope_reticle]), so it keeps the game's place while the aim is off
// the view instead of being sent off it. Called once for each, all clips of
// one Scaleform. `name` heads its log lines and is kept, so it is a literal.
void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::ShipReticle& cfg, const code::ScaleformSlots& slots, std::uintptr_t release,
             bool ship, bool overlay, const char* name);

}  // namespace uht::creation::ship_reticle
