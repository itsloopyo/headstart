// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "pose_applier.h"

// The game's world ray cast (CPhysicsSystem's, discover.h Ray) as the lean
// clamp's query: a sphere swept out of line casts, each filtered as the
// game's third-person camera filters its own, so what keeps that camera out
// of walls keeps the lean out of them. Runs on the thread that updates the
// camera, inside its update.
namespace uht::avalanche2::lean {

// The query, keeping the eye `radiusCm` off whatever the cast hits.
uht::view::LeanQuery Query(const found::Ray& ray, double radiusCm);

}  // namespace uht::avalanche2::lean
