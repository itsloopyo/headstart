// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "fb_math.h"
#include "ray.h"

namespace uht::frostbite::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;

cam::LineSweep g_sweep;

V3 FromShared(const math::Vec3& v) { return nd::FromSharedDir({v.x, v.y, v.z}); }

// The shared frame is the game's with its axes renamed, in centimetres (nd_math.h).
cam::LineHit Cast(void*, const math::Vec3& start, const math::Vec3& direction, float length) {
    const V3 from = FromShared(start) * (1.0 / kCmPerMetre);
    const ray::Hit met = ray::Cast(from, from + FromShared(direction) * (length / kCmPerMetre));
    cam::LineHit out;
    out.queried = met.cast;
    out.hit = met.hit;
    if (!met.hit) return out;
    out.distance = static_cast<float>(met.along * length);
    const nd::cu::FVector n = nd::ToSharedDir(met.normal);
    out.normal = {static_cast<float>(n.X), static_cast<float>(n.Y), static_cast<float>(n.Z)};
    return out;
}

// The wall the lean last met. Asked for while nothing is cast, it keeps a lean that eases out from going through it.
cam::LeanObstruction g_last{true, true, 0.0f};

cam::LeanObstruction Sweep(void*, const math::Vec3& start, const math::Vec3& direction, float maxDistance) {
    if (!ray::Resting()) g_last = cam::LineSweepTravelQuery(&g_sweep, start, direction, maxDistance);
    return g_last;
}

}  // namespace

uht::view::LeanQuery Query(double radiusCm) {
    g_sweep.cast = &Cast;
    g_sweep.settings.radius = static_cast<float>(radiusCm);
    ::cameraunlock::logging::Line("lean: kept %.0f cm off walls", radiusCm);
    return {&Sweep, nullptr};
}

}  // namespace uht::frostbite::lean
