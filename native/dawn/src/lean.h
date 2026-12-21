// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "dawn_math.h"
#include "discover.h"
#include "pose_applier.h"

// The engine's own ray query (discover.h Rays), for two things: the lean kept
// out of walls, a sphere of `radiusCm` swept along the lean, made of line
// casts against the collision layers in `layers`; and how far the clean aim
// runs before it meets something, for the crosshair.
namespace uht::dawn::lean {

// The query for the pose applier, in its frame (view_types.h). The render
// thread, and only while Ready.
uht::view::LeanQuery Query(std::uint32_t layers, double radiusCm);

// Casts through the game's collision manager from now on (`rays.manager` set).
// `crosshairHolds`: the profile names the crosshair, so a stop of the query is reported as failed.
void Found(std::uintptr_t moduleBase, const found::Rays& rays, bool crosshair, bool crosshairHolds);

// Whether the query can run: Found has run and no cast has failed since.
bool Ready();

enum class Met { Something, Nothing, Failed };

// Whether the game has yet to build the collision manager the casts go through. While it
// has, a cast for the aim says the crosshair waits.
void AwaitManager(bool awaiting);

// Casts a line `rangeM` long from `eye` along the unit `forward` (world
// metres) against the layers in `layers`. Something: `distanceM` is how far
// along the line it met it. Failed: the query could not run (not Ready, a
// load, or the cast failed, which stops the query as the lean's does). The
// render thread.
Met Aim(const V3& eye, const V3& forward, double rangeM, std::uint32_t layers, double& distanceM);

}  // namespace uht::dawn::lean
