// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <cameraunlock/camera/lean_clamp.h>

#include "creation_code.h"
#include "creation_discovery.h"
#include "creation_profile.h"

// The lean kept out of walls with the game's own world pick, cast through the
// player's cell (creation_code.h FindCellPick), as fallout-4-headtracking
// src/lean_trace.cpp casts it.
namespace uht::creation::lean {

// One ray as the pick answered it: whether it ran, whether it hit, how far
// along it (0 to 1), the cosine of the hit's normal with the ray, and the hit
// body's collision filter (its layer in the low 7 bits).
struct Ray {
    bool queried = false;
    bool hit = false;
    float fraction = 0;
    float cosine = 0;
    std::uint32_t filter = 0;
};

// How many bodies that are not level geometry one lean ray passes, and how
// far past each it starts again, in game units.
constexpr int kMaxBodiesPassed = 8;
constexpr float kPassStepUnits = 1.0f;

// The room a lean has along its ray, in game units: `cast(from, length)` casts
// `length` units from `from` units along the ray. A hit on a layer not in
// `blocking` is passed; one on a blocking layer leaves the eye `standoff`
// units off the wall, measured along the wall's normal, so a glancing wall
// stops it further back along the ray. The ray reaches far enough past
// `maxDistance` to see a wall met at a tenth of a right angle.
template <class Cast>
cameraunlock::camera::LeanObstruction Walk(float maxDistance, float standoff, const std::vector<std::uint32_t>& blocking,
                                           Cast&& cast) {
    constexpr float kCosineFloor = 0.1f;
    const float range = maxDistance + standoff / kCosineFloor;
    float travelled = 0.0f;
    for (int pass = 0; pass < kMaxBodiesPassed; ++pass) {
        const Ray ray = cast(travelled, range - travelled);
        if (!ray.queried) return {false, false, 0.0f};
        if (!ray.hit) return {true, false, 0.0f};
        const float distance = travelled + ray.fraction * (range - travelled);
        if (std::find(blocking.begin(), blocking.end(), ray.filter & 0x7F) != blocking.end()) {
            const float room = distance - standoff / std::max(kCosineFloor, std::fabs(ray.cosine));
            return {true, true, std::max(room, 0.0f)};
        }
        travelled = distance + kPassStepUnits;
        if (travelled >= range) return {true, false, 0.0f};
    }
    return {true, false, 0.0f};
}

// Puts the query in; its answers are logged from then on. `playerGlobal` and
// the pick's functions are addresses in the running module. False, logged,
// when the init writes more of its buffer than the backend gives it.
bool Install(const Layout& layout, const code::CellPick& pick, const cameraunlock::memory::ModuleMap& map, std::uintptr_t moduleBase,
             const profile::Collision& collision);

// The LeanQueryFn PoseApplier calls, in the shared frame (cm, y flipped).
// `context` is the player's NiCamera, whose near plane the standoff keeps
// clear of.
cameraunlock::camera::LeanObstruction Query(void* context, const cameraunlock::math::Vec3& start,
                                            const cameraunlock::math::Vec3& direction, float maxDistance);

}  // namespace uht::creation::lean
