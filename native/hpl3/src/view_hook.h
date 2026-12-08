// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "config.h"
#include "discovery.h"
#include "game.h"
#include "pose_applier.h"
#include "profile.h"

// The head pose goes onto the game's camera for the length of one call to
// cScene::RenderViewport, the draw of the game's viewport, and comes straight
// back off it. Everything else the game asks of the camera (the interaction
// ray, the sound listener, enemy sight, scripts) runs on the clean camera, so
// the aim stays where the mouse put it.
// After amnesia-rebirth-headtracking src/camera_hook.cpp and src/mod.cpp.
namespace uht::hpl3::view {

// Resolves every path the profile names through `registry` (throwing on one the
// game does not register) and detours RenderViewport. `game` must outlive it.
void Install(const Game& game, const Registry& registry, std::uintptr_t moduleBase, uht::view::Session& session,
             const Config& config, Profile profile);

}  // namespace uht::hpl3::view
