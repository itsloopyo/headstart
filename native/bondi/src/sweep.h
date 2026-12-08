// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "bondi_math.h"
#include "pose_applier.h"
#include "scan.h"

// The game's own camera sphere cast, which its cameras use to keep out of walls,
// for the lean's collision and the reticle's aim point.
namespace uht::bondi::sweep {

// Finds the cast by its bytes and checks the collector it builds is the
// camera's (tbCameraClosestCdPointCollector). Throws with what did not match.
void Find(const scan::Image& image);

enum class Result { Clear, Hit };

// Sweeps a sphere of `radius` metres from `from` to `to` through the level,
// with the collision filter the game's camera uses. On a hit, `contact` is the
// point the cast reports. Only after Find.
Result Cast(const V3& from, const V3& to, double radius, V3* contact);

// The lean's world query, keeping the eye `standoffCm` off what the cast meets.
uht::view::LeanQuery LeanQuery(double standoffCm);

}  // namespace uht::bondi::sweep
