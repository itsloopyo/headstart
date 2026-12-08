// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_lean.h"

#include <algorithm>
#include <cstdint>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_live.h"
#include "rw_math.h"
#include "rw_types.h"

namespace uht::rw::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

using LineFn = bool(__cdecl*)(const float* from, const float* to, void* colPoint, void** entity, bool buildings, bool vehicles,
                              bool peds, bool objects, bool dummies, bool seeThrough, bool cameraIgnore, bool shootThrough);

const profile::Collision* g_collision = nullptr;
LineFn g_line = nullptr;
double g_cmPerUnit = 100;
cam::LineSweep g_sweep;

// The shared frame is in centimetres (rw_math.h's ToSharedDir).
V3 FromShared(const math::Vec3& v, double scale) { return FromSharedDir({v.x * scale, v.y * scale, v.z * scale}); }

cam::LineHit SharedCast(void*, const math::Vec3& start, const math::Vec3& direction, float length) {
    const V3 from = FromShared(start, 1.0 / g_cmPerUnit);
    const V3 dir = FromShared(direction, 1.0);
    const Hit h = Cast(from, from + dir * (length / g_cmPerUnit), false);
    cam::LineHit out;
    out.queried = h.queried;
    out.hit = h.hit;
    if (!h.hit) return out;
    out.distance = static_cast<float>(std::max(0.0, Dot(h.point - from, dir)) * g_cmPerUnit);
    const cu::FVector normal = ToSharedDir(h.normal);
    out.normal = {static_cast<float>(normal.X), static_cast<float>(normal.Y), static_cast<float>(normal.Z)};
    return out;
}

}  // namespace

void Install(const profile::Profile& p, double cmPerUnit) {
    if (!p.collision) return;
    g_collision = &*p.collision;
    g_cmPerUnit = cmPerUnit;
    g_line = reinterpret_cast<LineFn>(live::FunctionAddress(g_collision->lineOfSight));
    g_sweep.cast = &SharedCast;
    g_sweep.settings.radius = static_cast<float>(g_collision->shared.radiusCm);
    log::Line("lean: the line test is %s (%p), skipping the player through %s", g_collision->lineOfSight.c_str(),
              reinterpret_cast<void*>(g_line), g_collision->ignoreEntity.c_str());
}

bool Ready() { return g_line != nullptr; }

Hit Cast(const V3& from, const V3& to, bool peds) {
    Hit out;
    const std::uintptr_t ignoreAt = live::AddressOf(g_collision->ignoreEntity);
    if (!ignoreAt || !cameraunlock::memory::RangeWritable(ignoreAt, sizeof(std::uint32_t))) {
        static bool told = false;
        if (!told) log::Line("lean: %s cannot be written now, so no line is tested", g_collision->ignoreEntity.c_str());
        told = true;
        return out;
    }
    const bool inVehicle = g_collision->inVehicle && live::Truth(*g_collision->inVehicle).value_or(false);
    const std::optional<double> skip = live::Number(inVehicle ? g_collision->vehicle : g_collision->player);
    if (!skip || !*skip) return out;

    alignas(16) std::uint8_t colPoint[kColPointRoom] = {};
    void* entity = nullptr;
    float a[3], b[3];
    Store(from, a);
    Store(to, b);
    auto* ignore = reinterpret_cast<std::uint32_t*>(ignoreAt);
    const std::uint32_t before = *ignore;
    *ignore = static_cast<std::uint32_t>(*skip);
    const bool hit = g_line(a, b, colPoint, &entity, true, true, peds, true, true, false, false, false);
    *ignore = before;
    out.queried = true;
    out.hit = hit;
    if (hit) {
        out.point = Load(reinterpret_cast<const float*>(colPoint));
        out.normal = Load(reinterpret_cast<const float*>(colPoint + CurrentLayout().colPointNormal));
    }
    return out;
}

uht::view::LeanQuery Query() {
    if (!g_line || !g_collision->shared.enabled) return {};
    return {&cam::LineSweepTravelQuery, &g_sweep};
}

}  // namespace uht::rw::lean
