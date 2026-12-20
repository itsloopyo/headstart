// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <xmmintrin.h>

#include <cmath>
#include <cstring>

#include "game.h"

namespace uht::anvil::lean {
namespace {

using cameraunlock::camera::LeanObstruction;
using cameraunlock::math::Vec3;

// The query is built on the stack as the game's firearm builds it. Its size is
// not in the code discovery reads: in ACU.exe 1.5.0 the constructor writes up
// to 0x662 into it and the firearm's frame leaves it 0x670, and the mod this
// is ported from gives 0x680 (assassins-creed-unity-headtracking
// src/lean_trace.cpp:36-45).
constexpr std::size_t kQueryBytes = 0x800;
// A hit's position is its first three floats and its normal the three at
// +0x10 (the same file, lines 29-34). The firearm copies both out of a hit as
// two vectors (+0x579327), which fits; neither was seen in the game.
constexpr std::size_t kHitNormal = 0x10;

using ConstructFn = void*(__fastcall*)(void* query);
using CastFn = char(__fastcall*)(void* query, std::uintptr_t world, const __m128* origin, const __m128* direction, float length, std::uint8_t one,
                                 char zero);
using DestroyFn = void(__fastcall*)(void* results);

found::Ray g_ray;
float g_standoffCm = 0;

}  // namespace

LeanObstruction Answer(const Hit& hit, float range, float standoff) {
    LeanObstruction result;
    result.queried = true;
    if (!hit.hit || !(hit.along < range)) return result;
    const float approach = hit.approach >= kMinApproach ? hit.approach : kMinApproach;
    result.blocked = true;
    result.distance = std::fmax(0.0f, hit.along - standoff / approach);
    return result;
}

void Install(const found::Ray& ray, double standoffCm) {
    g_ray = ray;
    g_standoffCm = static_cast<float>(standoffCm);
}

LeanObstruction Query(void* context, const Vec3& start, const Vec3& direction, float maxDistance) {
    const std::uintptr_t world = static_cast<const Context*>(context)->world;
    if (!world) return {};
    const float rangeCm = Range(maxDistance, g_standoffCm);

    // The shared frame is the game's with X and Y swapped, in centimetres.
    const __m128 origin = _mm_setr_ps(start.y * 0.01f, start.x * 0.01f, start.z * 0.01f, 0.0f);
    const __m128 along = _mm_setr_ps(direction.y, direction.x, direction.z, 0.0f);
    alignas(16) std::uint8_t query[kQueryBytes];
    reinterpret_cast<ConstructFn>(game::At(g_ray.construct))(query);
    std::memcpy(query + g_ray.flags, &g_ray.shotFlags, sizeof g_ray.shotFlags);
    reinterpret_cast<CastFn>(game::At(g_ray.cast))(query, world, &origin, &along, rangeCm * 0.01f, 1, 0);

    std::uintptr_t hits = 0;
    std::uint16_t count = 0;
    std::memcpy(&hits, query + g_ray.results, sizeof hits);
    std::memcpy(&count, query + g_ray.results + g_ray.resultCount, sizeof count);
    Hit nearest;
    nearest.along = rangeCm;
    const float o[3] = {start.y * 0.01f, start.x * 0.01f, start.z * 0.01f}, d[3] = {direction.y, direction.x, direction.z};
    for (std::uint16_t i = 0; hits && i < count; ++i) {
        const auto* p = reinterpret_cast<const float*>(hits + std::size_t{i} * g_ray.resultStride);
        const auto* n = reinterpret_cast<const float*>(hits + std::size_t{i} * g_ray.resultStride + kHitNormal);
        // Measured as the hit's distance down the lean, which is what the clamp reasons in.
        const float alongCm = ((p[0] - o[0]) * d[0] + (p[1] - o[1]) * d[1] + (p[2] - o[2]) * d[2]) * 100.0f;
        if (!(alongCm >= 0.0f) || !(alongCm < nearest.along)) continue;
        nearest.hit = true;
        nearest.along = alongCm;
        // Only the normal's angle to the lean is used, not which way it faces.
        nearest.approach = std::fabs(n[0] * d[0] + n[1] * d[1] + n[2] * d[2]);
    }
    reinterpret_cast<DestroyFn>(game::At(g_ray.destroy))(query + g_ray.results);
    return Answer(nearest, rangeCm, g_standoffCm);
}

}  // namespace uht::anvil::lean
