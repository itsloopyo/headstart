// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "discovery.h"
#include "profile.h"
#include "reflection.h"
#include "reticle.h"
#include "trackers.h"

// The head pose goes into the eye an engine makes its player's view from,
// once a frame after PlayerCalcView has answered: the FPlayerSceneNode (or,
// with none, FCameraSceneNode) constructor BioShock's Vengeance hands a
// viewport, target, view actor, eye, rotation and the world's and the weapon's
// FOV; stock Unreal Engine 2's FCameraSceneNode constructor (viewport, view
// actor, eye, rotation, FOV); Unreal Engine 1's URender::CreateMasterFrame
// (viewport, eye, rotation, bounds). Only that view is turned, so the
// controller's own rotation, which the game aims and moves with, is never
// written, and every other view (a security camera, a mirror) is the game's own.
// Everything else that moves with the head (the crosshair, a followed light,
// worn actors, the player's own head) is placed from that posed frame.
namespace uht::ue2::player_view {

struct Entry {
    enum class Kind { SceneNode, CameraSceneNode, MasterFrame } kind;
    std::uintptr_t at = 0;
    std::string what;  // for the log
};

// The one constructor of `type` that takes a view actor, eye and two FOVs.
Entry FromConstructors(const std::vector<Constructor>& constructors, const char* type);

// `slot` is ProcessEvent's byte offset in the vtable (discovery.h); profile
// paths that call a function run through it. `lightMultiplier` is the light
// multiplier in force, named in the [[follow]] hook's log line.
// `reticleHooks` is what the profile's [reticle] is moved through.
void Install(const Reflection& refl, const Entry& entry, std::uint32_t slot, view::Trackers& trackers, Profile profile, double lightMultiplier,
             const reticle::Hooks& reticleHooks);

#ifdef UHT_DEV_INPUT
// Rig switches: the held weapon's pass left as the game built it, and [[worn]] actors left where the game put them.
void DevWeaponTurn(bool on);
void DevWorn(bool on);
void DevDumpNode(const std::wstring& file);
#endif

}  // namespace uht::ue2::player_view
