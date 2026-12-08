// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <optional>
#include <string>
#include <string_view>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "arx_math.h"
#include "world.h"

namespace uht::arx::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

struct Context {
    found::Level level;
    std::optional<found::Objects> objects;
    cam::LineSweep sweep;
    std::string lastSaid;
};

Context g_context;

void Say(std::string_view what) {
    if (g_context.lastSaid == what) return;
    g_context.lastSaid = what;
    log::Line("lean: %s", g_context.lastSaid.c_str());
}

// The world is in centimetres, as the shared frame is.
cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    const Context& c = *static_cast<const Context*>(context);
    cam::LineHit out;
    const V3 from = FromSharedPoint({start.x, start.y, start.z});
    const V3 dir = FromSharedDir({direction.x, direction.y, direction.z});
    const world::Scene scene = world::SceneNow(c.level, c.objects ? &*c.objects : nullptr);
    const world::Trace wall = world::Distance(scene, from, dir, length, world::Stops::Body);
    if (!wall.level) {
        Say(wall.why + ", so the lean is not kept out of walls");
        return out;
    }
    out.queried = true;
    Say(c.objects ? "kept out of the level's walls and the objects near the player" : "kept out of the level's walls");
    if (wall.hit) {
        out.hit = true;
        out.distance = static_cast<float>(*wall.hit);
    }
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::Level& level, const found::Objects* objects, double radiusCm) {
    g_context.level = level;
    if (objects) g_context.objects = *objects;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm out of the level's polygons (level pointer at %p)%s", radiusCm, reinterpret_cast<void*>(level.background),
              objects ? " and the faces of the objects near the player" : "");
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

}  // namespace uht::arx::lean
