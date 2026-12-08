// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"
#include "pose_applier.h"

// The scene's segment query (found::Camera::ray), the one the chase camera
// keeps itself out of walls with, and the boxes of the scene's doors and
// placeables (the query did not meet a closed door in rig run k6), as the lean clamp's query: a
// sphere swept out of segment casts that stop at the nearest of them.
// Runs on the game thread, inside the camera's draw.
namespace uht::odyssey::lean {

// The query, keeping the eye `radiusCm` off whatever the segment meets;
// without `solids`, off what the scene's segment query meets alone.
uht::view::LeanQuery Query(const found::Camera& camera, const found::Solids* solids, double radiusCm);

// The scene this frame's camera draws; 0 while there is none.
void SetScene(std::uintptr_t scene);

// The radius the next queries sweep, cm.
void SetRadius(double radiusCm);

}  // namespace uht::odyssey::lean
