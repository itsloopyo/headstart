// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cmath>
#include <string>
#include <string_view>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "odyssey_math.h"

namespace uht::aurora::lean {
namespace {

using odyssey::FromSharedPoint;
using odyssey::Sub;
using odyssey::V3;

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

struct Context {
    found::Camera camera;
    cam::LineSweep sweep;
    std::uintptr_t scene = 0;
    std::string lastSaid;
    // What this sweep's first hit met, said once the sweep is done.
    const char* met = nullptr;
};

Context g_context;

void Say(std::string_view why) {
    if (g_context.lastSaid == why) return;
    g_context.lastSaid = why;
    log::Line("lean: %s", g_context.lastSaid.c_str());
}

// The first thing the query meets on the segment, the level's geometry or an
// object.
cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    Context& c = *static_cast<Context*>(context);
    cam::LineHit out;
    if (!c.scene) {
        Say("the camera draws no scene, so the lean is not kept out of walls");
        return out;
    }
    const V3 a = FromSharedPoint({start.x, start.y, start.z});
    const V3 b = FromSharedPoint({start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length});
    const game::RayResult ray = game::Ray(c.camera, c.scene, a, b);
    if (!ray.answered) {
        Say("the scene's hit check did not read or did not land in the exe's code, so the lean is not kept out of walls");
        return out;
    }
    out.queried = true;
    if (!ray.hit) return out;
    if (!c.met) c.met = ray.geometry ? "the hit check met the level's geometry" : "the hit check met an object in the scene";
    const V3 d = Sub(*ray.hit, a);
    out.hit = true;
    out.distance = static_cast<float>(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) * kCmPerMetre);
    return out;
}

cam::LeanObstruction Sweep(void* context, const math::Vec3& start, const math::Vec3& direction, float maxDistance) {
    Context& c = *static_cast<Context*>(context);
    c.met = nullptr;
    const cam::LeanObstruction hit = cam::LineSweepTravelQuery(&c.sweep, start, direction, maxDistance);
    if (c.met) Say(c.met);
    return hit;
}

}  // namespace

uht::view::LeanQuery Query(const found::Camera& camera, double radiusCm) {
    g_context.camera = camera;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off walls by the scene's hit check (its vtable +0x%X)", radiusCm, camera.sceneHitCheck);
    return {&Sweep, &g_context};
}

void SetScene(std::uintptr_t scene) { g_context.scene = scene; }

void SetRadius(double radiusCm) { g_context.sweep.settings.radius = static_cast<float>(radiusCm); }

}  // namespace uht::aurora::lean
