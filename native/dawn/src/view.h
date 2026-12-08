// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "config.h"
#include "dawn_math.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what the game draws, never on the camera it plays with.
// The game writes its camera's transform into a render graph camera node each
// frame (discover.h CameraNode); the backend writes the head-posed transform
// over it as the node's render call starts, and the node keeps it while the
// frame is built from it, its view, projection, visibility and the world's
// pipeline camera, until the game writes the node again. The camera entity
// the game aims, moves and traces with is never written. The pose is held off
// by the game's own state (discover.h States).
namespace uht::dawn::view {

// Whether the game is loading, or has no state yet. Any thread, after Install.
bool Loading();

// `firstPerson` is where the node keeps the first-person pass's projection,
// which holds the weapon on the crosshair (none: the weapon is drawn as the
// game sets it); `lean` keeps the lean out of walls (none: not kept out); the
// clean aim is traced against the collision layers in `aimLayers` for the
// crosshair; `sights` reads the player's sights each frame (sights.h), else
// the sights are not read.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, std::uintptr_t moduleBase,
             const found::CameraNode& node, std::optional<std::int32_t> firstPerson, const found::States& states,
             const uht::view::LeanQuery& lean, std::uint32_t aimLayers, bool sights);

// Where what the game's aim meets shows in a frame drawn with the head pose
// (dawn_math.h AimOnScreen), and that frame's projection's width per unit of
// its height ([1][1] over [0][0]).
struct DrawnAim {
    ScreenPoint at;
    double aspect = 0;
};

// The aim in the last frame drawn with the head pose; nothing when that frame
// was drawn as the game set it or its aim could not be traced. Any thread.
std::optional<DrawnAim> AimOffset();
// The game state context found after Install (discover.h FindStateContext).
void SetStateContext(std::uint32_t rva);

}  // namespace uht::dawn::view
