// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"
#include "pose_applier.h"

// The scene's hit check (found::Camera::sceneHitCheck), the one the camera's
// mouse pick sends its ray through, as the lean clamp's query: a sphere swept
// out of segment casts that stop at the level's geometry or an object.
// Runs on the game thread, inside the camera's draw.
namespace uht::aurora::lean {

// The query, keeping the eye `radiusCm` off whatever the segment meets.
uht::view::LeanQuery Query(const found::Camera& camera, double radiusCm);

// The scene this frame's camera draws; 0 while there is none.
void SetScene(std::uintptr_t scene);

// The radius the next queries sweep, cm.
void SetRadius(double radiusCm);

}  // namespace uht::aurora::lean
