// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::cathode::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

using RaycastFn = bool(__cdecl*)(const float* from, const float* to, float* fraction, float* normal, std::uint32_t layer);

struct Context {
    found::Raycast raycast;
    std::uint32_t layer = 0;
    cam::LineSweep sweep;
};

Context g_context;

V3 FromSharedPoint(const math::Vec3& v) { return FromSharedDir({v.x / kCmPerMetre, v.y / kCmPerMetre, v.z / kCmPerMetre}); }

// The shared frame is the engine's with its axes renamed (cathode_math.h), centimetres.
cam::LineHit SharedCast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    const Context& c = *static_cast<const Context*>(context);
    const V3 from = FromSharedPoint(start);
    const V3 to = FromSharedPoint({start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length});
    const Ray ray = Cast(c.raycast, from, to, c.layer);
    cam::LineHit out;
    out.queried = ray.queried;
    if (!ray.distance) return out;
    out.hit = true;
    out.distance = static_cast<float>(*ray.distance * kCmPerMetre);
    const cu::FVector n = ToSharedDir(ray.normal);
    out.normal = {static_cast<float>(n.X), static_cast<float>(n.Y), static_cast<float>(n.Z)};
    return out;
}

}  // namespace

bool WorldUp(const found::Raycast& raycast) { return *reinterpret_cast<const std::uintptr_t*>(raycast.world) != 0; }

Ray Cast(const found::Raycast& raycast, const V3& from, const V3& to, std::uint32_t layer) {
    Ray out;
    if (!WorldUp(raycast)) return out;
    alignas(16) float a[4] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z), 0};
    alignas(16) float b[4] = {static_cast<float>(to.x), static_cast<float>(to.y), static_cast<float>(to.z), 0};
    alignas(16) float normal[4] = {};
    float fraction = 1;
    out.queried = true;
    if (!reinterpret_cast<RaycastFn>(raycast.function)(a, b, &fraction, normal, layer)) return out;
    out.distance = fraction * Length(Sub(to, from));
    out.normal = {normal[0], normal[1], normal[2]};
    return out;
}

uht::view::LeanQuery Query(const found::Raycast& raycast, std::uint32_t layer, double radiusCm) {
    g_context.raycast = raycast;
    g_context.layer = layer;
    g_context.sweep.cast = &SharedCast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off walls by the game's raycast (%p) on %s", radiusCm, reinterpret_cast<void*>(raycast.function),
              raycast.layers[layer].c_str());
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

}  // namespace uht::cathode::lean
