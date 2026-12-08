// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <string>
#include <string_view>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "dark_math.h"
#include "world.h"

namespace uht::dark::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

// A line is walked in steps of a tenth of a foot (3 cm), and the solid it
// meets is found to a hundredth of one.
constexpr double kStepUnits = 0.1;
constexpr double kPrecisionUnits = 0.01;

struct Context {
    found::CellLookup lookup;
    cam::LineSweep sweep;
    std::string lastSaid;
};

Context g_context;

void Say(std::string_view what) {
    if (g_context.lastSaid == what) return;
    g_context.lastSaid = what;
    log::Line("lean: %s", g_context.lastSaid.c_str());
}

cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    const Context& c = *static_cast<const Context*>(context);
    cam::LineHit out;
    const V3 from = FromSharedPoint({start.x, start.y, start.z});
    const V3 dir = FromSharedDir({direction.x, direction.y, direction.z});
    const double reach = length / kCmPerUnit;
    const auto solid = world::FirstSolid(c.lookup, from, dir, reach, kStepUnits, kPrecisionUnits);
    if (!solid) {
        Say("a cast starts inside the level's solid, so the lean is not kept out of walls there");
        return out;
    }
    out.queried = true;
    Say("kept out of the level's solid");
    if (*solid < reach) {
        out.hit = true;
        out.distance = static_cast<float>(*solid * kCmPerUnit);
    }
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::CellLookup& lookup, double radiusCm) {
    g_context.lookup = lookup;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm out of the level's solid by the engine's cell lookup (%p)", radiusCm,
              reinterpret_cast<void*>(lookup.function));
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

}  // namespace uht::dark::lean
