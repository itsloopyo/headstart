// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "cdc_math.h"
#include "player.h"

namespace uht::cdc::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

using TraceFn = char(__fastcall*)(void* world, void* edx, std::uint32_t kind, const float* start, const float* end, void* hit, void* const* ignore,
                                  int ignoreCount);

struct Context {
    found::Trace trace;
    found::Hit hit;
    // The record the trace fills, 16-byte aligned for the trace's movaps; the
    // casts all run on the game thread.
    std::vector<unsigned char> record;
    unsigned char* Record() { return record.data() + (16 - reinterpret_cast<std::uintptr_t>(record.data()) % 16) % 16; }
    found::Player player;
    cam::LineSweep sweep;
    float eyeW = 1.0f;
    std::string lastSaid;
};

Context g_context;

void Say(std::string_view why) {
    if (g_context.lastSaid == why) return;
    g_context.lastSaid = why;
    log::Line("lean: %s", g_context.lastSaid.c_str());
}

V3 ToWorld(const math::Vec3& shared) {
    return Scale(Mirror({shared.x, shared.y, shared.z}), g_context.trace.unitsPerMetre / kCmPerMetre);
}

cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    Context& c = *static_cast<Context*>(context);
    cam::LineHit out;
    void* world = nullptr;
    if (!cameraunlock::memory::SafeCopy(&world, c.trace.world, 4) || !world) {
        Say("the game has no collision world yet, so the lean is not kept out of walls");
        return out;
    }
    void* self = Entity(c.player);
    if (!self) {
        Say("there is no player yet, so the lean is not kept out of walls");
        return out;
    }
    std::uintptr_t vtable = 0;
    TraceFn fn = nullptr;
    if (!cameraunlock::memory::SafeCopy(&vtable, reinterpret_cast<std::uintptr_t>(world), 4) || !cameraunlock::memory::SafeCopy(&fn, vtable + c.trace.traceSlot, 4) || !fn) {
        Say("the collision world could not be read, so the lean is not kept out of walls");
        return out;
    }
    const V3 a = ToWorld(start);
    const V3 b = ToWorld({start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length});
    alignas(16) float from[4] = {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z), c.eyeW};
    alignas(16) float to[4] = {static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z), c.eyeW};
    unsigned char* hit = c.Record();
    std::memset(hit, 0, c.hit.size);
    void* ignore[2] = {self, nullptr};
    const char blocked = fn(world, nullptr, c.trace.kind, from, to, hit, ignore, 1);
    out.queried = true;
    Say("the game's world trace answers");
    if (!blocked) return out;
    const auto* p = reinterpret_cast<const float*>(hit + c.hit.point);
    out.hit = true;
    out.distance = static_cast<float>(Length(Sub({p[0], p[1], p[2]}, a)) * kCmPerMetre / c.trace.unitsPerMetre);
    if (c.hit.normal) {
        const auto* n = reinterpret_cast<const float*>(hit + *c.hit.normal);
        const V3 normal = Mirror({n[0], n[1], n[2]});
        out.normal = {static_cast<float>(normal.x), static_cast<float>(normal.y), static_cast<float>(normal.z)};
    }
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const found::Trace& trace, const found::Hit& hit, const found::Player& player, double radiusCm) {
    g_context.trace = trace;
    g_context.hit = hit;
    g_context.record.assign(hit.size + 15, 0);
    g_context.player = player;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    log::Line("lean: kept %.0f cm off walls by the game's world trace (query kind 0x%08X), its hit record 0x%X bytes with the point at +0x%X",
              radiusCm, trace.kind, hit.size, hit.point);
    if (hit.normal) log::Line("lean: the trace's surface normal is at +0x%X", *hit.normal);
    else log::Line("lean: the trace's surface normal was not found, so the sweep measures surfaces with side rays: %s", hit.normalWhy.c_str());
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

void SetRadius(double radiusCm) { g_context.sweep.settings.radius = static_cast<float>(radiusCm); }

void SetEyeW(float w) { g_context.eyeW = w; }

}  // namespace uht::cdc::lean
