// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "pose_applier.h"
#include "profile.h"

// The head pose goes into the render camera's camera-to-world transform just
// before UpdateViewMatrix inverts it, so the view matrix, the history entry the
// next frame reprojects against and the frustum are all built from the tracked
// eye. It stays there for the rest of the frame (the renderer reads the
// transform again later) and comes back out at the top of the next
// ViewManager::Update, before the engine blends from it or copies it into its
// own state. Car control, physics, AI and the network read the camera the game
// computed. After wreckfest-2-headtracking src/camera_hook.cpp.
namespace uht::bugbear::view {

// Installs both hooks. Throws when one cannot be installed.
void Install(const Resolved& resolved, std::uintptr_t moduleBase, uht::view::Session& session, const profile::Profile& prof);

// After Install.
const uht::view::PoseApplier& Applier();

// The render camera's world position, as it was last drawn from; false when
// the view manager or its camera does not read.
bool RenderCameraPosition(float (&out)[3]);

}  // namespace uht::bugbear::view
