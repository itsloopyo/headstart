// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "cathode_math.h"
#include "discover.h"
#include "pose_applier.h"

// CATHODE's world raycast (discover.h Raycast) as the lean clamp's query and
// as the aim's trace. Havok's castRay writes its per-thread timers, so every
// cast runs on the game's main thread, from the camera publish, which runs
// after the physics step has finished (alien-isolation-headtracking's
// notes, "Session (2026-09-29) - lean collision").
namespace uht::cathode::lean {

struct Ray {
    // Whether the cast ran: false while the game has no Havok world.
    bool queried = false;
    std::optional<double> distance;  // metres from `from`, when it hit
    V3 normal;
};

// Whether the game has a Havok world for Cast to run in.
bool WorldUp(const found::Raycast& raycast);

// The first surface on `layer` between `from` and `to` (metres).
Ray Cast(const found::Raycast& raycast, const V3& from, const V3& to, std::uint32_t layer);

// The lean clamp's query: a sphere of `radiusCm` swept out of line casts on `layer`.
uht::view::LeanQuery Query(const found::Raycast& raycast, std::uint32_t layer, double radiusCm);

}  // namespace uht::cathode::lean
