// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "odyssey_math.h"

namespace uht::odyssey::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

struct Context {
    found::Camera camera;
    std::optional<found::Solids> solids;
    cam::LineSweep sweep;
    std::uintptr_t scene = 0;
    std::string lastSaid, lastSaidOfBoxes;
    // This sweep's boxes, read once for all its casts, and what its first hit met.
    game::SolidsRead solidsRead;
    const char* met = nullptr;
};

Context g_context;

void Say(std::string_view why, std::string& last = g_context.lastSaid) {
    if (last == why) return;
    last = why;
    log::Line("lean: %s", last.c_str());
}

// The first thing on the segment: what the query meets, the area's geometry
// or a model, or the box of a door or a placeable (the query did not meet a
// closed door in rig run k6). The player's own body is
// not met: from inside the head, first-person leans of 30 cm left and right
// and 40 cm forward moved the eye in full with no hit (rig run k4).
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
        Say("the scene's segment query did not read or did not land in the exe's code, so the lean is not kept out of walls");
        return out;
    }
    out.queried = true;
    std::optional<double> metres;
    const char* met = nullptr;
    if (ray.hit) {
        const V3 d = Sub(*ray.hit, a);
        metres = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        met = ray.what == 2 ? "a cast met the area's geometry through the scene's segment query" : "a cast met a model through the scene's segment query";
    }
    std::optional<V3> normal;
    for (const game::SolidBox& solid : c.solidsRead.boxes) {
        const std::optional<BoxEntry> entry = EntersBox(solid.box, a, b);
        if (!entry) continue;
        const double boxMetres = entry->fraction * length / kCmPerMetre;
        if (metres && *metres <= boxMetres) continue;
        metres = boxMetres;
        normal = entry->normal;
        met = solid.door ? "a cast met a door's box" : "a cast met a placeable's box";
    }
    if (!metres) return out;
    if (normal) {
        const Vec3 n = ToSharedDirection(*normal);
        out.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
    }
    if (!c.met) c.met = met;
    out.hit = true;
    out.distance = static_cast<float>(*metres * kCmPerMetre);
    return out;
}

cam::LeanObstruction Sweep(void* context, const math::Vec3& start, const math::Vec3& direction, float maxDistance) {
    Context& c = *static_cast<Context*>(context);
    c.solidsRead.boxes.clear();
    c.met = nullptr;
    if (c.solids && c.scene) {
        game::Solids(*c.solids, c.scene, c.solidsRead);
        const game::SolidsRead& read = c.solidsRead;
        if (!read.answered) {
            Say("the scene's list of models did not read, so this lean is kept out of walls alone", c.lastSaidOfBoxes);
        } else if (!read.undecoded) {
            c.lastSaidOfBoxes.clear();
        } else {
            char why[160];
            std::snprintf(why, sizeof why, "a model's owner type getter (%08X) is not `mov eax, [ecx + field]; ret`, so its models are not checked",
                          static_cast<unsigned>(read.undecoded));
            Say(why, c.lastSaidOfBoxes);
        }
    }
    const cam::LeanObstruction hit = cam::LineSweepTravelQuery(&c.sweep, start, direction, maxDistance);
    if (hit.blocked && c.met) Say(c.met);
    return hit;
}

}  // namespace

uht::view::LeanQuery Query(const found::Camera& camera, const found::Solids* solids, double radiusCm) {
    g_context.camera = camera;
    if (solids) g_context.solids = *solids;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off walls by the scene's segment query (its vtable +0x%X)", radiusCm, camera.ray);
    if (solids)
        log::Line("lean: and off the boxes of the doors and placeables in the scene's models (list +0x%X, count +0x%X; a model's owner type at "
                  "vtable +0x%X, place +0x%X, turn +0x%X, box +0x%X to +0x%X)",
                  solids->models, solids->count, solids->ownerType, solids->position, solids->orientation, solids->boxMin, solids->boxMax);
    return {&Sweep, &g_context};
}

void SetScene(std::uintptr_t scene) { g_context.scene = scene; }

void SetRadius(double radiusCm) { g_context.sweep.settings.radius = static_cast<float>(radiusCm); }

}  // namespace uht::odyssey::lean
