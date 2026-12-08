// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"
#include "pose_applier.h"

// The game's static world trace (CWorld.StaticTrace's call into the physics
// world, discover.h Trace) as the lean clamp's query: a sphere swept out of
// line traces against the collision groups StaticTrace takes when a script
// names none. Runs on the game thread, inside the camera calculation.
namespace uht::red3::lean {

// The query, keeping the eye `radiusCm` off whatever the trace hits.
uht::view::LeanQuery Query(const found::Trace& trace, double radiusCm);

// The world this frame's camera belongs to; 0 while there is none.
void SetWorld(std::uintptr_t world);

// The radius the next queries sweep, cm.
void SetRadius(double radiusCm);

}  // namespace uht::red3::lean
