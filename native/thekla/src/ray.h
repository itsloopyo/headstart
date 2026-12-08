// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <cstring>

#include "discover.h"
#include "thekla_math.h"

// The engine's own "what does this ray hit", made from the four calls its ray
// helper makes (discover.h Ray): gather the entities along the segment,
// reset a hit record, cast against them with the helper's masks, free the
// gathered array. Pure geometry: the interaction pick one level up, which
// starts panel traces and plays sounds, is never called
// (the-witness-headtracking's notes, "World ray"). The game thread.
namespace uht::thekla::ray {

struct Hit {
    bool queried = false;  // the world was there to ask
    bool hit = false;
    double distance = 0;   // metres along the ray
};

inline Hit Cast(const found::Ray& r, const V3& origin, const V3& direction, double maxDistance) {
    Hit out;
    const std::uintptr_t globals = *reinterpret_cast<const std::uintptr_t*>(r.globals);
    if (!globals || !(maxDistance > 0)) return out;
    using GatherFn = void (*)(std::uintptr_t, const float*, const float*, std::uint32_t, void*, float, float);
    using InitFn = void* (*)(void*);
    using CastFn = void (*)(const float*, const float*, float, std::uint32_t, std::uint32_t, void*, void*);
    using FreeFn = void (*)(void*);
    const float start[3] = {static_cast<float>(origin.x), static_cast<float>(origin.y), static_cast<float>(origin.z)};
    const float dir[3] = {static_cast<float>(direction.x), static_cast<float>(direction.y), static_cast<float>(direction.z)};
    const float end[3] = {static_cast<float>(origin.x + direction.x * maxDistance), static_cast<float>(origin.y + direction.y * maxDistance),
                          static_cast<float>(origin.z + direction.z * maxDistance)};
    // Each zeroed whole, as the helper zeroes the array; discovery refuses a
    // record or an array larger than these.
    alignas(16) unsigned char gathered[found::kGatheredBufferBytes] = {};
    alignas(16) unsigned char hit[found::kHitBufferBytes] = {};
    reinterpret_cast<GatherFn>(r.gather)(globals, start, end, r.gatherMask, gathered, 0.0f, 0.0f);
    reinterpret_cast<InitFn>(r.init)(hit);
    reinterpret_cast<CastFn>(r.cast)(start, dir, static_cast<float>(maxDistance), r.include, r.exclude, hit, gathered);
    reinterpret_cast<FreeFn>(r.free)(gathered + r.gatheredData);
    out.queried = true;
    if (hit[r.hitFlag] != 0) {
        float distance = 0;
        std::memcpy(&distance, hit + r.hitDistance, sizeof distance);
        if (distance >= 0 && distance <= maxDistance) {
            out.hit = true;
            out.distance = distance;
        }
    }
    return out;
}

}  // namespace uht::thekla::ray
