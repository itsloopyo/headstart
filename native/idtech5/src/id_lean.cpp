// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "id_lean.h"

#include <cmath>
#include <cstring>

#include "id_frame.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idt {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;

const cameraunlock::memory::ProcessMemory g_mem;

// idClip's translation as the weapon code calls it, the argument order read
// from its call sites in both Wolfenstein builds: clip, an out query handle, a
// trace_t result whose being non-null asks for the synchronous path (checked
// at load, TestsResultFirst), start, end, a null clip model for a point trace,
// the model's axis, the contents mask, the entity to skip, a flag, and the
// label.
using TranslationFn = std::uint64_t*(__fastcall*)(void*, std::uint64_t*, void*, const Vec3*, const Vec3*, void*,
                                                   const Mat3*, std::uint32_t, std::int32_t, std::uint8_t, const char*);

// Void's line check (dishonored-2-headtracking src/voidengine/world_trace.h):
// its first argument is dead, it reads the physics world off idGameLocal
// itself, and it leaves the distance alone when nothing is hit.
using WorldLineFn = bool(__fastcall*)(void*, const Vec3*, const Vec3*, std::uint32_t, float*);


}  // namespace

WorldClip FindWorldClip(const Discovery& d, LiveObject& game) {
    WorldClip out;
    if (d.worldLine) {
        out.level = game.Get() != 0;
        return out;
    }
    const std::uintptr_t client = g_mem.Ptr(d.clientGlobal);
    const std::uintptr_t level = game.Get();
    if (!client || !level) return out;
    // The player's entity, as the weapon trace skips it: the first of
    // idGameLocal.playerEntities.
    const std::uintptr_t list =
        g_mem.Ptr(level + static_cast<std::uintptr_t>(d.layout.players) + static_cast<std::uintptr_t>(d.layout.listData));
    const std::uintptr_t player = list ? g_mem.Ptr(list) : 0;
    if (!player || !g_mem.Get(player + static_cast<std::uintptr_t>(d.layout.entityNumber), out.pass)) return out;
    out.clip = client + static_cast<std::uintptr_t>(d.layout.clientClip);
    return out;
}

std::optional<float> TraceLine(const Discovery& d, const WorldClip& world, std::uint32_t mask, const Vec3& from, const Vec3& to,
                               const char* label) {
    if (d.worldLine) {
        if (!world.level) return std::nullopt;
        const float length = std::sqrt((to.x - from.x) * (to.x - from.x) + (to.y - from.y) * (to.y - from.y) +
                                       (to.z - from.z) * (to.z - from.z));
        if (!(length > 0.0f)) return std::nullopt;
        float distance = 0.0f;
        if (reinterpret_cast<WorldLineFn>(d.worldLine)(nullptr, &from, &to, mask, &distance)) return 1.0f;
        const float fraction = distance / length;
        if (!(fraction >= 0.0f)) return std::nullopt;
        return fraction < 1.0f ? fraction : 1.0f;
    }
    if (!world.clip) return std::nullopt;
    const Mat3 identity;
    alignas(16) std::uint8_t result[kTraceBuffer] = {};
    std::uint64_t query = 0;
    reinterpret_cast<TranslationFn>(d.translation)(reinterpret_cast<void*>(world.clip), &query, result, &from, &to, nullptr,
                                                   &identity, mask, world.pass, 0, label);
    float fraction = 0;
    std::memcpy(&fraction, result + d.layout.traceFraction, sizeof fraction);
    if (!(fraction >= 0.0f && fraction <= 1.0f)) return std::nullopt;
    return fraction;
}

LeanTrace::LeanTrace(const Discovery& d, LiveObject& game, std::uint32_t mask, double radiusCm, double cmPerUnit)
    : d_(d), game_(game), mask_(mask), cmPerUnit_(cmPerUnit) {
    sweep_.cast = &LeanTrace::Cast;
    sweep_.cast_context = this;
    sweep_.settings.radius = static_cast<float>(radiusCm);
}

void LeanTrace::Begin() { world_ = FindWorldClip(d_, game_); }

cam::LineHit LeanTrace::Cast(void* self, const math::Vec3& start, const math::Vec3& direction, float length) {
    const LeanTrace& t = *static_cast<const LeanTrace*>(self);
    cam::LineHit hit;
    const Vec3 from = FromShared({start.x, start.y, start.z}, t.cmPerUnit_);
    const Vec3 to = FromShared({start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length},
                                t.cmPerUnit_);
    const std::optional<float> fraction = TraceLine(t.d_, t.world_, t.mask_, from, to, "UniversalHeadTracking lean");
    if (!fraction) return hit;
    hit.queried = true;
    hit.hit = *fraction < 1.0f;
    hit.distance = *fraction * length;
    return hit;
}

}  // namespace uht::idt
