// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "config.h"
#include "cry1_discovery.h"
#include "cry_profile.h"
#include "pose_applier.h"

// CryEngine 1's view: the head pose goes into CSystem's view camera for the
// length of ISystem::Render and comes off after it, so the game's own camera,
// its aim and its traces stay where the mouse put them.
namespace uht::cry1::view {

struct ModuleSpan {
    std::uintptr_t begin = 0, end = 0;
    bool Contains(std::uintptr_t at) const { return at >= begin && at < end; }
};

// What discovery found, and the DLLs the engine's objects are told apart by.
struct Engine {
    System system;
    GameSlots game;
    Script script;
    Physics physics;
    RayHit rayHit;
    Console console;
    // The flashlight's code and the entity system's GetEntity, or why not.
    std::optional<Flashlight> flashlight;
    EntitySlots entitySlots;
    std::string flashlightWhy;
    // The renderer's near pass, which draws the first-person weapon, and the
    // CCamera fields its SetCamera reads.
    NearPass nearPass;
    // Where the view camera keeps its place, angles and viewport size.
    CameraLayout camera;
    ModuleSpan crySystem, cryGame, cryScript, cryPhysics, cryEntity, cry3DEngine, renderer;
};

#ifdef UHT_DEV_INPUT
// Dev builds only: a rig drops Lua in this file and the backend runs it once in
// the game's script system on the next frame, then renames it .done.
void SetDevLuaFile(const std::wstring& path);
#endif

void Install(const Engine& engine, uht::view::Session& session, const Config& config,
             const cry::profile::Profile& profile);

}  // namespace uht::cry1::view
