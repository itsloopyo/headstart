// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "cry_game.h"

// Moves the game's own HUD crosshair onto where the clean aim lands once the
// head has turned the picture off it. Both Kingdom Come mods ship this and
// measured it to about a pixel (kingdom-come-deliverance-headtracking
// src/cursor_hook.cpp; the KCD2 mod's
// src/cursor_hook.cpp). The HUD places its crosshair in the game's update, so it
// takes the aim of the last frame drawn; once no frame has handed one in for
// 250 ms (a menu, the pose held off) the game places it alone.
namespace uht::cryhud {

void Install(std::uintptr_t moduleBase, const cry::HudCursor& cursor);

// The drawn camera's width-to-height ratio, for every frame drawn, posed or not.
void NoteRatio(float ratio);

// The clean and tracked camera of the frame being drawn, with the camera's
// vertical field of view and width-to-height ratio.
void Submit(const float clean[12], const float tracked[12], float fovRadians, float ratio);

}  // namespace uht::cryhud
