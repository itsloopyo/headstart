// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "view_state.h"

// The player's auto-aim pick casts along the world camera's forward, and the
// player's shots steer toward the point it hits. Run while the pose is on, it
// cast along the head's forward and the shots landed off the reticle. New
// Vegas runs it on the render thread, where it is handed the clean camera for
// the call (a rig caught it inside the posed window once); Fallout 3 runs it
// on a worker thread while the frame is drawn, reaching the camera only
// through its loads of the SceneGraph global, so those are pointed at a
// stand-in scene graph whose camera is the latest of four clean copies, made
// on the render thread at the frame's first cull of the world camera, or at
// Present when it had none.
namespace uht::gamebryo::view::pick {

// Hooks the pick, or makes the stand-in when discovery found the pick's
// SceneGraph loads (they are pointed at it at the first Present with a camera).
void Install();

// At the frame's first cull of the world camera, before the pose goes on: a
// clean copy for the stand-in, from the camera's clean rotation and eye.
void AtFirstCull(const std::uint8_t* camera, const float* matrix, const float* eye);

// At Present, after the pose came off; the eye still carries `rigApplied`, the
// rig's share of the lean.
void AtPresent(const V3& rigApplied);

}  // namespace uht::gamebryo::view::pick
