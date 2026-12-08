// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "avalanche2_math.h"
#include "game.h"

namespace uht::avalanche2::lean {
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

void Say(std::string_view why) {
    if (g_context.lastSaid == why) return;
    g_context.lastSaid = why;
    log::Line("lean: %s", g_context.lastSaid.c_str());
}

cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    Context& c = *static_cast<Context*>(context);
    cam::LineHit out;
    const V3 from = FromSharedPoint({start.x, start.y, start.z});
    const V3 along = FromSharedDirection({direction.x, direction.y, direction.z});
    bool asked = false;
    const std::optional<game::RayHit> hit = game::RayCast(c.ray, from, along, length / kCmPerMetre, asked);
    if (!asked) {
        Say("there is no physics system, so the lean is not kept out of walls");
        return out;
    }
    out.queried = true;
    Say("the game's ray cast answers");
    if (!hit) return out;
    out.hit = true;
    out.distance = static_cast<float>(hit->distanceM * kCmPerMetre);
    const Vec3 n = ToSharedDirection(hit->normal);
    out.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::Ray& ray, double radiusCm) {
    if (ray.filterSize > game::kFilterRoom)
        throw std::runtime_error("the camera collision's ray filter is " + std::to_string(ray.filterSize) + " bytes, more than the room kept for it");
    g_context.ray = ray;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off walls by the game's ray cast, filtered as its camera's", radiusCm);
    if (!ray.normal) log::Line("lean: the ray cast's normal was not found: %s; the lean measures surfaces with side rays", ray.normalWhy.c_str());
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

}  // namespace uht::avalanche2::lean
