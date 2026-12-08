// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "cdc_math.h"
#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the cdc engine's camera.
//
// The camera manager's update rebuilds the active camera's world transform
// from the player's look each frame; straight after it the pose goes into
// that transform, so everything drawn from it follows the head. The player
// camera's world slot is then served two ways: the reads that build the drawn
// view (discover.h Camera::renderReads) and every read from another thread
// (the render thread) get the posed transform, and every other game-thread
// read (aim, interaction, AI, audio) gets the clean one the game
// built. The design is the standalone mod's, verified in the game:
// deus-ex-human-revolution-headtracking src/camera_hook.cpp (UpdateDetour,
// AccessorDetour, PatchAccessor).
namespace uht::cdc::view {

struct Setup {
    found::Camera camera;
    std::optional<found::Frame> frame;
    double unitsPerMetre = 0;
    std::optional<found::Player> player;
    std::optional<found::Sights> sights;
    uht::view::LeanQuery lean;
    double collisionRadiusCm = 0;
};

// This frame's views, for the crosshair. Game thread.
struct Frame {
    bool posed = false;
    Transform clean, drawn;
    // The engine's projection: tan of half the vertical FOV, and its aspect
    // (tan of half the horizontal over that), 0 when the game has none.
    double tanHalfFov = 0, aspect = 0;
    float markerOpacity = 0;
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// The frame the last update drew, when it was this thread's.
const Frame* Current();

}  // namespace uht::cdc::view
