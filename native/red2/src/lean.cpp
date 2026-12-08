// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#ifdef UHT_DEV_INPUT
#include <Windows.h>
#endif

#include <cmath>
#include <optional>
#include <string>
#include <string_view>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "red_math.h"

namespace uht::red2::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

struct Context {
    found::Trace trace;
    cam::LineSweep sweep;
    std::uintptr_t world = 0;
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
    if (!c.world) {
        Say("there is no world, so the lean is not kept out of walls");
        return out;
    }
    const std::uintptr_t physics = game::Read<std::uintptr_t>(c.world + c.trace.physics).value_or(0);
    if (!physics) {
        Say("the world has no physics, so the lean is not kept out of walls");
        return out;
    }
    const V3 a = FromSharedPoint({start.x, start.y, start.z});
    const V3 b = FromSharedPoint({start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length});
    const std::optional<game::Hit> hit = game::StaticTrace(c.trace, physics, a, b);
    out.queried = true;
    Say("the game's static trace answers");
    if (!hit) return out;
    const V3& p = hit->position;
    out.hit = true;
    out.distance = static_cast<float>(std::sqrt((p.x - a.x) * (p.x - a.x) + (p.y - a.y) * (p.y - a.y) + (p.z - a.z) * (p.z - a.z)) * kCmPerMetre);
    const Vec3 n = ToSharedDirection(hit->normal);
    out.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
#ifdef UHT_DEV_INPUT
    static ULONGLONG saidAt = 0;
    if (GetTickCount64() - saidAt >= 1000) {
        saidAt = GetTickCount64();
        log::Line("lean: the trace from (%.2f %.2f %.2f) to (%.2f %.2f %.2f) m hits at (%.2f %.2f %.2f), %.1f cm out, normal (%.2f %.2f %.2f)", a.x, a.y,
                  a.z, b.x, b.y, b.z, p.x, p.y, p.z, out.distance, hit->normal.x, hit->normal.y, hit->normal.z);
    }
#endif
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::Trace& trace, double radiusCm) {
    g_context.trace = trace;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off walls by the game's static trace on layer %u", radiusCm, trace.layer);
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

void SetWorld(std::uintptr_t world) { g_context.world = world; }

void SetRadius(double radiusCm) { g_context.sweep.settings.radius = static_cast<float>(radiusCm); }

}  // namespace uht::red2::lean
