// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <string>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "ray.h"
#include "thekla_math.h"

namespace uht::thekla::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

struct Context {
    found::Ray ray;
    cam::LineSweep sweep;
    std::string lastSaid;
};

Context g_context;

// Asked on every line cast of every sweep, so `what` is compared as it is,
// with no string made of it.
void Say(const char* what) {
    if (g_context.lastSaid == what) return;
    g_context.lastSaid = what;
    log::Line("lean: %s", what);
}

cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    const Context& c = *static_cast<const Context*>(context);
    cam::LineHit out;
    const V3 from = FromSharedPoint({start.x, start.y, start.z});
    const V3 dir = FromSharedDir({direction.x, direction.y, direction.z});
    const ray::Hit hit = ray::Cast(c.ray, from, dir, length / kCmPerMetre);
    if (!hit.queried) {
        Say("no world is loaded to ask, so the lean is not kept out of walls");
        return out;
    }
    out.queried = true;
    Say("kept out of the world");
    if (hit.hit) {
        out.hit = true;
        out.distance = static_cast<float>(hit.distance * kCmPerMetre);
    }
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::Ray& ray, double radiusCm) {
    g_context.ray = ray;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm out of the world by the engine's ray (masks 0x%X, 0x%X, 0x%X)", radiusCm, ray.gatherMask, ray.include,
              ray.exclude);
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

}  // namespace uht::thekla::lean
