// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "config.h"
#include "engine.h"
#include "image.h"
#include "pose_applier.h"
#include "profile.h"

// The head pose goes onto the player's camera object for the length of
// ILTRenderer::RenderCamera, and back after it: the world, the view model, the
// shadows and the lights are drawn from the turned view, while everything the
// game does between frames (firing, picking what is under the crosshair,
// moving the player) reads the camera it placed itself. HUD elements the game
// projects onto world positions after the draw are projected through the
// drawn view. After fear-headtracking src/camera_hook.cpp.
namespace uht::lithtech::view {

void Install(Engine& engine, const Module& exe, const std::vector<Module>& gameModules, uht::view::Session& session,
             const Config& config, Profile profile);

}  // namespace uht::lithtech::view
