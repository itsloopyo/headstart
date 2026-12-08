// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <string>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "kex_math.h"
#include "raycast.h"

namespace uht::kexdark::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

struct Context {
    found::Raycast raycast;
    cam::LineSweep sweep;
    std::string lastSaid;
};

Context g_context;

void Say(const char* what) {
    if (g_context.lastSaid == what) return;
    g_context.lastSaid = what;
    log::Line("lean: %s", what);
}

cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    const Context& c = *static_cast<const Context*>(context);
    cam::LineHit out;
    const V3 from = dark::FromSharedPoint({start.x, start.y, start.z});
    const V3 dir = dark::FromSharedDir({direction.x, direction.y, direction.z});
    const raycast::Hit hit = raycast::Cast(c.raycast, from, from + dir * (length / dark::kCmPerUnit));
    if (!hit.queried) {
        Say("the portal service is not up, so the lean is not kept out of walls");
        return out;
    }
    out.queried = true;
    Say("kept out of the level's walls");
    if (hit.hit) {
        out.hit = true;
        out.distance = static_cast<float>(dark::Length(hit.at - from) * dark::kCmPerUnit);
    }
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::Raycast& raycast, double radiusCm) {
    g_context.raycast = raycast;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm out of the level's walls by the engine's raycast (service %p, slot +0x%X)", radiusCm,
              reinterpret_cast<void*>(raycast.service), static_cast<unsigned>(raycast.slot));
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

}  // namespace uht::kexdark::lean
