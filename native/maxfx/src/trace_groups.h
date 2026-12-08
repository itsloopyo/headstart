// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

// The collision groups Max Payne 2's crosshair traces against, read off its
// call to X_LineSegmentTest::findClosestPointOfCollision in
// X_GameObjectsMFC.dll, so the lean's line test meets what the crosshair does.
namespace uht::maxfx::trace_groups {

struct Groups {
    // A body is met when its groups share a bit with `include` and none with `exclude`.
    std::uint32_t include = 0, exclude = 0;
};

// The one call to findClosestPointOfCollision, through its import from
// X_PhysicalSimulationMFC.dll, in X_Crosshair::update or a function it calls,
// that pushes both groups as values and ignores no body (null for both bodies
// to skip), in the image at `base` (X_GameObjectsMFC.dll, laid out and
// relocated as the loader does). Nothing, with `why` saying what was not
// found, when there is not exactly one or the image cannot be read.
std::optional<Groups> Find(std::uintptr_t base, std::string& why);

}  // namespace uht::maxfx::trace_groups
