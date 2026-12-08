// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "config.h"
#include "cry_discovery.h"
#include "cry_game.h"
#include "cry_profile.h"
#include "pose_applier.h"

// The head pose goes into CSystem's view camera for the length of
// ISystem::Render and comes out again before Render returns, so the frame is
// drawn and culled through the head while everything the game runs outside
// Render (aim, shots, interaction, the next update) reads the camera the mouse
// set. prey-headtracking ships this as its render-only mode
// (src/PreyHeadTracking/mods/CryEngineCamera.cpp:439-459, aim clean, world
// markers drawn off the head); kingdom-come-deliverance-headtracking measured
// interaction there holding to about 20 degrees of head turn, against about 25
// with a private camera copy.
// What `game` found goes in with it: the HUD crosshair (cry_hud_cursor.h) or a
// Flash reticle (cry_flash_reticle.h), the player's head (cry_head.h), the gate
// and [ads] values, the head-mounted light (cry_head_light.h), turned from
// SetViewCamera, and the render pass and tracked calls.
namespace uht::cryview {

// The modules each part is in: all one in Kingdom Come and Prey. A build that
// keeps the engine in its own DLLs has the framework, the values read through
// it and the player's look IK in CryAction.dll (Crysis) or the exe (Crysis
// Warhead), and the physical world the lean's query calls into in
// CryPhysics.dll; the rest is the engine's.
struct Modules {
    cameraunlock::memory::ModuleMap engine;
    cameraunlock::memory::ModuleMap framework;
    cameraunlock::memory::ModuleMap physics;
    // Every game module but the engine's and the framework's, for the values
    // whose calls run from the framework into the game's own DLL, which is not
    // named (Crysis: the actor and the weapon in CryGame.dll).
    std::vector<cameraunlock::memory::ModuleMap> code;
};

void Install(const cry::Discovery& discovery, const cry::Game& game, const Modules& modules, view::Session& session,
             const Config& config, const cry::profile::Profile& profile);

}  // namespace uht::cryview
