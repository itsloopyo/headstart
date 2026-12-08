// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "cry_game.h"

// Lands what the HUD places over the world (KCD2's speech over a speaker's
// head) over its anchor in the view the frame is drawn through. The HUD places
// it in the game's update, through the renderer's ProjectToScreen, which
// projects through the view camera; outside ISystem::Render that holds the
// game's own camera. The point each of the HUD's calls hands in is moved to
// sit in front of the game's camera as it will sit in front of the drawn view,
// taken from the last frame drawn. Every other caller (the interaction pick,
// combat targeting) projects through the game's own camera as before. A frame
// drawn as the game set it leaves the HUD's calls alone until one is drawn
// through the head again, and so does ISystem::Render not running for 250 ms.
// The calls are carried only on the thread Render runs on.
namespace uht::cryhudprojection {

// `cameraOffset` is where ISystem keeps the view camera.
void Install(std::uintptr_t moduleBase, const cry::HudProjection& projection, std::uint32_t cameraOffset);

// From ISystem::Render, before it draws: hooks the renderer's ProjectToScreen
// once the renderer exists and is one discovery read. `tracked` is the frame's
// drawn view, null when the frame is drawn as the game set it, and `scale` the
// tangent of its FOV over the game's own (GameFov; 1 at the game's own).
void Update(void* system, const float clean[12], const float* tracked, float scale);

// While the head pose is in the view camera, ProjectToScreen already projects
// through it.
void PoseIn(bool in);

}  // namespace uht::cryhudprojection
