// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "iv_discovery.h"
#include "iv_game.h"
#include "pose_applier.h"

// Keeps a lean out of the walls through the game's own world line test
// (iv_game.h line_test), from the clean eye along the lean, swept into
// a sphere by the shared line sweep. The trace skips the player's ped on foot
// and the player's vehicle in one, since the eye sits inside either.
namespace uht::rage::iv::lean {

struct Probe {
    Test lineTest;                 // iv_game.h
    std::uintptr_t playerPed = 0;  // iv_discovery.h FindPlayerPed
    InVehicle inVehicle;           // iv_discovery.h FindInVehicle
    std::uint32_t flags = 0;       // what the trace hits ([collision] line_flags)
    double radiusCm = 0;
};

// The query for PoseApplier::Compute; `probe` is copied and kept for the game's life.
uht::view::LeanQuery Query(const Probe& probe);

// The entity the player rides, which the trace skips: his vehicle while he is
// in one, else his ped, or null with no player. Only after Query.
void* Carrier();

// The game's world line test from `from` to `to` (metres), skipping the same
// entity the lean does: true with `distanceM` from `from` to the first hit.
// Only after Query.
bool Trace(const float from[3], const float to[3], float& distanceM);

}  // namespace uht::rage::iv::lean
