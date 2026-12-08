// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "iw_math.h"
#include "trace.h"

namespace uht::iw::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

struct Context {
    found::Trace trace;
    cam::LineSweep sweep;
};

Context g_context;

V3 ToWorld(const math::Vec3& shared) { return Scale(Mirror({shared.x, shared.y, shared.z}), 1.0 / kCmPerUnit); }

cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    const Context& c = *static_cast<const Context*>(context);
    const math::Vec3 end{start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length};
    const trace::Hit hit = trace::Line(c.trace, ToWorld(start), ToWorld(end));
    cam::LineHit out;
    out.queried = true;
    if (!(hit.fraction < 1)) return out;
    out.hit = true;
    out.distance = static_cast<float>(hit.fraction * length);
    const V3 n = Mirror(hit.normal);
    out.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::Trace& trace, double radiusCm) {
    g_context.trace = trace;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off walls by the game's world trace (contents mask 0x%08X)", radiusCm, trace.mask);
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

}  // namespace uht::iw::lean
