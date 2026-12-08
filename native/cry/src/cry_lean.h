// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "cry_discovery.h"
#include "pose_applier.h"

// Keeps a lean out of walls: a sphere swept from the clean eye along the lean
// (cameraunlock-core lean_line_sweep.h), each of its lines one call of the
// engine's own IPhysicalWorld::RayWorldIntersection, through the world
// discovery found (cry_discovery.h PhysicalWorld).
namespace uht::crylean {

// `radiusCm` is the sphere's radius and the clamp's skin; it must exceed the
// camera's near clip.
// `module` is the game module the world's vtable and its ray query must be in
// (CryPhysics.dll in a build that keeps the engine in its own DLLs); a call
// through anything else is refused and the lean left as asked.
view::LeanQuery Install(const cameraunlock::memory::ModuleMap& module, const cry::PhysicalWorld& world, double radiusCm);

}  // namespace uht::crylean
