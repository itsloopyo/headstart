// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <cstdint>
#include <string>

#include "x64/image.h"

// Saber's gs engine (RoadCraft): every address the backend needs, found in a copy
// of the running module from strings, unwind data, instruction-shape contracts and
// register data flow. No byte run of game code is matched and no build is pinned.
// Ported from roadcraft-headtracking src/builds (a07a0ba), where it was checked
// against both Steam builds' hand-measured offsets.
namespace uht::saber::gs {

using x64::ImageView;

struct Offsets {
    // Camera::SetTransform(camera, position, up row, right row, forward row).
    // Writes the camera's world matrix and rebuilds its view, frustum planes and
    // corners from it, so composing the head pose into its arguments turns
    // rendering, visibility and the HUD's world markers together.
    unsigned camera_set_transform_rva;
    // The two returns from SetTransform inside the camera component system, the
    // only caller that drives the camera the player looks through. Both are arms
    // of one per-frame call site; a trace saw only the second taken.
    unsigned camera_system_return_a_rva;
    unsigned camera_system_return_b_rva;
    // Full horizontal and vertical FOV in degrees, in the camera object.
    unsigned camera_horizontal_fov;
    unsigned camera_vertical_fov;
    // The UI loading screen singleton: non-null from the start of a level load
    // until the player is handed the vehicle.
    unsigned loading_screen_global_rva;
};

struct DiscoveryResult {
    Offsets offsets{};
    unsigned camera_size = 0;
    unsigned camera_aspect = 0;
    // SetHorizontalFov(camera, degrees): the vertical one goes with it by the aspect, and the window on the near plane that
    // the frustum's planes and corners are made from. SetTransform makes them anew from that window.
    unsigned camera_set_fov = 0;
    unsigned camera_component_vtable = 0;
    unsigned camera_component_member = 0;
    std::string error;
};

// All or nothing: false leaves `result` empty but for `error`.
bool DiscoverRuntime(ImageView image, DiscoveryResult& result);

}  // namespace uht::saber::gs
