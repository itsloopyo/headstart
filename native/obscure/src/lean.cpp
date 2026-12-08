// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cmath>
#include <cstdint>

#include <cameraunlock/logging/file_log.h>

#include "discover.h"
#include "zoe.h"

namespace uht::obscure::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

// CNoeWorld's segment query, __thiscall: every surface the segment from
// `start` to `end` crosses is added to `hits`, and it answers whether there
// was one.
using SegmentFn = int(__fastcall*)(void* world, void* edx, void* hits, const float* start, const float* end);
// The hit list's constructor, rewind and clear (which deletes each hit), and
// its next, which answers the next hit or null; all __thiscall.
using ListFn = void(__fastcall*)(void* hits);
using NextFn = std::uintptr_t(__fastcall*)(void* hits);


const found::Collision& Col() { return *found::Get().collision.value; }

// The player's own query ahead of a character drops two collision types (discover.cpp).
bool PassedThrough(std::uint32_t type) { return type == Col().passes[0] || type == Col().passes[1]; }

using code::U32;

cam::LineSweep g_sweep;

struct Hit {
    float distance = 0;
    float normal[3]{};
};

// The nearest surface the segment meets, in the game frame. Clear is
// `queried` with no hit; no collision world is not `queried`.
std::optional<Hit> Nearest(const float* from, const float* to, bool& queried) {
    queried = false;
    if (!found::Get().collision.value) return std::nullopt;
    const std::uintptr_t game = found::Game();
    if (!game) return std::nullopt;
    // 0 between levels.
    const std::uintptr_t world = U32(game + Col().world);
    if (!world) return std::nullopt;
    alignas(16) std::uint8_t hits[found::kHitListRoom]{};
    reinterpret_cast<ListFn>(Col().construct)(hits);
    reinterpret_cast<SegmentFn>(Col().segment)(reinterpret_cast<void*>(world), nullptr, hits, from, to);
    queried = true;
    std::optional<Hit> out;
    reinterpret_cast<ListFn>(Col().rewind)(hits);
    while (const std::uintptr_t hit = reinterpret_cast<NextFn>(Col().next)(hits)) {
        if (PassedThrough(U32(U32(U32(hit + Col().hitObject) + Col().objectCollision) + Col().collisionType))) continue;
        const auto* p = reinterpret_cast<const float*>(hit + Col().hitPoint);
        const float d = std::sqrt((p[0] - from[0]) * (p[0] - from[0]) + (p[1] - from[1]) * (p[1] - from[1]) +
                                  (p[2] - from[2]) * (p[2] - from[2]));
        if (out && d >= out->distance) continue;
        const auto* n = reinterpret_cast<const float*>(hit + Col().hitNormal);
        out = Hit{d, {n[0], n[1], n[2]}};
    }
    reinterpret_cast<ListFn>(Col().clear)(hits);
    return out;
}

// The shared frame is the game's with Y negated (zoe.h), both in centimetres.
cam::LineHit Cast(void*, const math::Vec3& start, const math::Vec3& direction, float length) {
    cam::LineHit out;
    const float from[3] = {start.x, -start.y, start.z};
    const float to[3] = {start.x + direction.x * length, -(start.y + direction.y * length), start.z + direction.z * length};
    const std::optional<Hit> hit = Nearest(from, to, out.queried);
    if (!hit) return out;
    out.hit = true;
    out.distance = hit->distance;
    out.normal = {hit->normal[0], -hit->normal[1], hit->normal[2]};
    return out;
}

}  // namespace

void Init(double radiusCm) {
    g_sweep.cast = &Cast;
    g_sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off the level by the collision world's segment query (%p)", radiusCm,
              reinterpret_cast<void*>(Col().segment));
}

uht::view::LeanQuery Query() { return {&cam::LineSweepTravelQuery, &g_sweep}; }

uht::view::AimCast Aim() { return {&Cast, nullptr}; }

std::optional<double> FirstHit(const V3& from, const V3& to) {
    float a[3], b[3];
    Store(from, a);
    Store(to, b);
    bool queried = false;
    const std::optional<Hit> hit = Nearest(a, b, queried);
    if (!hit) return std::nullopt;
    return hit->distance;
}

}  // namespace uht::obscure::lean
