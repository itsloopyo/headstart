// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "pose_applier.h"

// The lean is kept out of the level through Max Payne 2's own line test,
// X_LineSegmentTest in X_PhysicalSimulationMFC.dll: a sphere of `radiusCm`
// swept along the lean, made of line casts against the level geometry the
// game traces its crosshair against. Max Payne keeps its collision inside
// its exe, which exports none of it, so it has no query.
namespace uht::maxfx::lean {

// The query for the pose applier, or nothing where the game does not load
// X_PhysicalSimulationMFC.dll, with `why` saying so. Throws when the DLL is
// loaded and one of the exports is missing.
std::optional<uht::view::LeanQuery> Query(double radiusCm, std::string& why);

// Keeps the camera's whole near plane out of a wall too: the swept radius is
// the profile's, or the reach of the near plane's corners from the eye,
// whichever is further. `nearUnits` is the camera's near plane, `tanHalfH`
// the tangent of half its horizontal field of view; the screen is taken to
// be no taller than it is wide. The game thread, before the Compute that sweeps.
void KeepNearPlaneOut(double nearUnits, double tanHalfH);

}  // namespace uht::maxfx::lean
