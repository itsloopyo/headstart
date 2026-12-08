// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean_trace.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "frame.h"
#include "session.h"

namespace uht::ue2::lean_trace {
namespace {

namespace log = cameraunlock::logging;

// Actor.Trace on the pawn: the function and where its parameters sit.
struct Trace {
    std::uintptr_t function = 0;
    std::int32_t size = 0;
    std::int32_t hitLocation = -1, traceEnd = -1, traceStart = -1, traceActors = -1, extent = -1, result = -1;
    std::uint32_t traceActorsMask = 0;
};

struct State {
    Trace trace;
    std::uintptr_t traceClass = 0;
    std::uintptr_t tracer = 0;
    std::vector<std::uint8_t> params;  // Trace's block, kept between calls
    bool hitLogged = false;
};
State g;

// Actor.Trace(out HitLocation, out HitNormal, TraceEnd, TraceStart,
// bTraceActors, Extent, ...) as this game declares it; the parameters are
// taken by name, so one the game adds or reorders is filled or left zero.
void Learn(std::uintptr_t pawn) {
    const Reflection& r = session::Refl();
    const std::uintptr_t cls = r.Class(pawn);
    if (cls == g.traceClass) return;
    g.traceClass = cls;
    g.trace = {};
    g.trace.function = r.FindFunction(cls, "Trace");
    if (!g.trace.function) throw std::runtime_error(r.ClassName(pawn) + " has no Trace function for the lean to stop at walls");
    g.trace.size = r.ParmsSize(g.trace.function);
    std::string names;
    for (const auto& [name, p] : r.Parameters(g.trace.function)) {
        names += (names.empty() ? "" : ", ") + name;
        if (_stricmp(name.c_str(), "HitLocation") == 0) g.trace.hitLocation = p.offset;
        else if (_stricmp(name.c_str(), "TraceEnd") == 0) g.trace.traceEnd = p.offset;
        else if (_stricmp(name.c_str(), "TraceStart") == 0) g.trace.traceStart = p.offset;
        else if (_stricmp(name.c_str(), "Extent") == 0) g.trace.extent = p.offset;
        else if (_stricmp(name.c_str(), "ReturnValue") == 0) g.trace.result = p.offset;
        else if (_stricmp(name.c_str(), "bTraceActors") == 0) {
            g.trace.traceActors = p.offset;
            g.trace.traceActorsMask = r.BoolMask(p);
        }
    }
    if (g.trace.hitLocation < 0 || g.trace.traceEnd < 0 || g.trace.traceStart < 0 || g.trace.result < 0)
        throw std::runtime_error("Trace(" + names + ") lacks HitLocation, TraceEnd, TraceStart or its return value");
    log::Line("collision: the lean is traced with %s.Trace(%s)%s", r.ClassName(pawn).c_str(), names.c_str(),
              g.trace.extent < 0 ? ", which takes no extent, so a line" : "");
}

cameraunlock::camera::LeanObstruction Query(void*, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& dir, float maxCm) {
    const Profile& profile = session::GameProfile();
    const double k = profile.cmPerUnit;
    const double radius = profile.collision.radiusCm / k;
    const FVector from{static_cast<float>(start.x / k), static_cast<float>(start.y / k), static_cast<float>(start.z / k)};
    // A box sweep stops with the box's centre a radius off what it hits; a
    // line runs a radius further and the eye is held that far back.
    const bool box = g.trace.extent >= 0;
    const double reach = maxCm / k + (box ? 0 : radius);
    const FVector to{static_cast<float>(from.x + dir.x * reach), static_cast<float>(from.y + dir.y * reach), static_cast<float>(from.z + dir.z * reach)};
    std::vector<std::uint8_t>& params = g.params;
    ZeroParms(params, g.trace.size);
    std::memcpy(params.data() + g.trace.traceEnd, &to, sizeof(to));
    std::memcpy(params.data() + g.trace.traceStart, &from, sizeof(from));
    if (box) {
        const FVector extent{static_cast<float>(radius), static_cast<float>(radius), static_cast<float>(radius)};
        std::memcpy(params.data() + g.trace.extent, &extent, sizeof(extent));
    }
    if (g.trace.traceActors >= 0) std::memcpy(params.data() + g.trace.traceActors, &g.trace.traceActorsMask, 4);
    session::Invoke(g.tracer, g.trace.function, params.data());
    std::uintptr_t hitActor = 0;
    std::memcpy(&hitActor, params.data() + g.trace.result, 4);
    FVector hit;
    std::memcpy(&hit, params.data() + g.trace.hitLocation, sizeof(hit));
    // Trace answers the level's own geometry as the LevelInfo, so a hit is
    // any actor at all.
    if (!hitActor) return {true, false, 0.0f};
    const double dx = hit.x - from.x, dy = hit.y - from.y, dz = hit.z - from.z;
    const double along = (dx * dir.x + dy * dir.y + dz * dir.z) * k;
    if (!g.hitLogged) {
        g.hitLogged = true;
        log::Line("collision: first hit, %s at %.1f cm along a %.1f cm lean", session::Refl().Name(hitActor).c_str(), along, maxCm);
    }
    return {true, true, static_cast<float>(std::max(0.0, box ? along : along - profile.collision.radiusCm))};
}

}  // namespace

view::LeanQuery From(std::uintptr_t pawn) {
    Learn(pawn);
    g.tracer = pawn;
    return {&Query, nullptr};
}

}  // namespace uht::ue2::lean_trace
