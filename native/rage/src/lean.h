// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "pose_applier.h"

// Keeps a lean out of the walls through the game's own line probe: a
// synchronous shape test from the clean eye along the lean, read back through
// the shape test result native, swept into a sphere by the shared line sweep.
namespace uht::rage::lean {

struct Probe {
    std::uintptr_t player = 0;  // () -> Ped, the entity the probe skips
    std::uintptr_t start = 0;   // (x1, y1, z1, x2, y2, z2, flags, ignore, options) -> handle
    std::uintptr_t result = 0;  // (handle, BOOL* hit, Vector3* end, Vector3* normal, Entity* hit) -> status
    std::int64_t flags = 0;
    std::int64_t options = 0;
    double radiusCm = 0;
};

// The query for PoseApplier::Compute; `probe` is copied and kept for the
// game's life.
uht::view::LeanQuery Query(const Probe& probe);

}  // namespace uht::rage::lean
