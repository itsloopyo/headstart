// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on CATHODE's camera.
//
// The camera publish (discover.h Publish) reads the chosen camera entity's
// orientation and eye and builds everything the frame is drawn and culled
// from. The pose goes on the entity for the publish alone and comes straight
// off when it returns, so the view, the shadows and the cull set follow the
// head while the rest of the frame sees the game's own camera. The publish
// also caches an eye and a forward on the render camera, which gameplay aims
// with; those are put back to the clean ones for each gameplay task and back
// to the drawn ones after, since the render jobs that gather the main view's
// lights and build its render and shadow lists read them too. Those jobs run
// on other threads during gameplay tasks, so they and the gameplay tasks are
// kept from running at the same time (cache_gate.h). ENTITY_MANAGER, which
// places what hangs off the camera (the torch, the space suit's helmet), runs
// with the head on the entity, turned by the light multiplier so the torch
// leads the eyes. The design and every finding behind it are the
// standalone mod's, verified in the game: alien-isolation-headtracking
// src/AlienIsolationHeadTracking/engine_camera_hooks.cpp and its notes,
// Sessions 6 to 10.
namespace uht::cathode::view {

struct Setup {
    found::Publish publish;
    found::Tasks tasks;
    found::Pause pause;
    // The raycast, with the layers the lean and the aim run on, when found.
    std::optional<found::Raycast> raycast;
    std::optional<std::uint32_t> aimLayer;
    double aimMetres = 100;
    uht::view::LeanQuery lean;
    bool hud = false;
    // What the player camera's follow modifier means, when the profile says
    // and the game's code shows where it is kept (modifierAt).
    std::optional<profile::Modifier> modifier;
    found::Modifier modifierAt;
    // The image's read-only data, where every vtable the game's classes have lies.
    found::code::Range rdata;
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

}  // namespace uht::cathode::view
