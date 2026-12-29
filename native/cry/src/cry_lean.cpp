// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_lean.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "cry_frame.h"

namespace uht::crylean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

// SRWIParams as the three games fill it before the call (KCD1 WHGame.dll
// 0x41B324-0x41B412, KCD2 0x44D042-0x44D146, Prey's builder 0x124CF40):
// org +0x18, dir +0x24 (the whole ray, not a unit vector), objtypes +0x30,
// flags +0x34, hits +0x38, nMaxHits +0x40. Prey's is 0x70 long (a collision
// class at +0x60) and the game zeroes it whole first; every field left zero
// here is what the engine's own calls leave.
constexpr std::size_t kParamsSize = 0x100;
constexpr std::size_t kOrg = 0x18, kDir = 0x24, kObjTypes = 0x30, kFlags = 0x34, kHits = 0x38, kMaxHits = 0x40;
// ent_static | ent_sleeping_rigid | ent_rigid | ent_terrain: what the games'
// own camera and AI line checks ask for. ent_living (8) is left out, so the
// player's own body, which the eye starts inside, and every other character
// are not hit.
constexpr std::int32_t kObjTypesValue = 0x107;
// rwi_stop_at_pierceable: foliage and glass stop the line as walls do, the
// flags the games' own calls pass (KCD1 0xF).
constexpr std::int32_t kFlagsValue = 0xF;
// ray_hit opens with the hit's distance along the ray, in metres; the rest of
// the hit is not read. One hit is asked for; 0x100 holds it in every build.
constexpr std::size_t kHitSize = 0x100;

using RayWorldIntersectionFn = int(__fastcall*)(void* world, const void* params, const char* nameTag, int caller);
// CryEngine 2's, its arguments one by one (Crysis; cry_discovery.h PhysicalWorld).
using FlatRayWorldIntersectionFn = int(__fastcall*)(void* world, const float* org, const float* dir, int objtypes,
                                                    unsigned flags, void* hits, int nMaxHits, void* skipEnts, int nSkipEnts,
                                                    void* foreignData, int iForeignData, const char* nameTag,
                                                    void* hitLast, int caller);

std::uintptr_t g_global = 0;
std::uint32_t g_slot = 0;
std::int32_t g_caller = 0;
std::optional<std::uint32_t> g_envOffset;
bool g_flatArgs = false;
cam::LineSweep g_sweep;
cameraunlock::memory::ModuleMap g_module;
bool g_refused = false;
double g_radiusCm = 0;

constexpr char kNameTag[] = "RayWorldIntersection(HeadTracking)";

bool InReadonly(std::uintptr_t at) {
    for (const cameraunlock::memory::Range& r : g_module.readonly)
        if (r.Contains(at)) return true;
    return false;
}

// The world pointer and its vtable, read where a stale world (the game
// tearing its level down) faults instead of crashing the game. No C++ objects
// here: __try cannot share a function with unwinding. False when either read
// faulted.
bool ReadWorld(void** world, std::uintptr_t* vtable) {
    __try {
        *world = CU_SEH_LOAD(reinterpret_cast<void* const*>(g_global));
        if (g_envOffset && *world)
            *world = CU_SEH_LOAD(reinterpret_cast<void* const*>(reinterpret_cast<std::uintptr_t>(*world) + *g_envOffset));
        *vtable = *world ? CU_SEH_LOAD(reinterpret_cast<const std::uintptr_t*>(*world)) : 0;
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

bool Finite(const math::Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

cam::LineHit CastAt(std::int32_t kinds, const math::Vec3& start, const math::Vec3& direction, float length) {
    cam::LineHit out;
    if (g_refused) return out;
    // A NaN or infinite line is never handed to the physics; the sweep goes
    // unanswered for that frame and the lean is left as asked.
    if (!Finite(start) || !Finite(direction) || !std::isfinite(length)) {
        static bool told = false;
        if (!told) log::Line("lean: a line that is not finite was not cast (the eye or the lean is NaN or infinite)");
        told = true;
        return out;
    }
    void* world = nullptr;
    std::uintptr_t vtable = 0;
    if (!ReadWorld(&world, &vtable)) {
        g_refused = true;
        log::Line("lean: reading the physical world at %p faulted; the lean is left as asked from now on",
                  reinterpret_cast<void*>(g_global));
        return out;
    }
    if (!world) {
        static bool told = false;
        if (!told) log::Line("lean: the physical world is not made yet; the lean is left as asked until it is");
        told = true;
        return out;
    }
    // The world's vtable must be the module's own, the whole slot inside it,
    // and the slot's code the module's, or discovery took another object's
    // global: nothing is called through it.
    const bool own = InReadonly(vtable) && InReadonly(vtable + g_slot + sizeof(std::uintptr_t) - 1);
    const std::uintptr_t query = own ? *reinterpret_cast<const std::uintptr_t*>(vtable + g_slot) : 0;
    if (!own || !g_module.InCode(query)) {
        g_refused = true;
        log::Line("lean: the physical world's vtable (%p) or its +0x%x (%p) is not the module's own; the lean is left as "
                  "asked from now on",
                  reinterpret_cast<void*>(vtable), g_slot, reinterpret_cast<void*>(query));
        return out;
    }
    alignas(16) std::uint8_t params[kParamsSize]{};
    alignas(16) std::uint8_t hit[kHitSize]{};
    const float none = -1.0f;
    std::memcpy(hit, &none, sizeof(none));
    // The shared frame is centimetres with X and Y swapped from Cry's metres (cry_frame.h).
    const cry::frame::cu::FVector org = cry::frame::Swap(start.x / 100.0, start.y / 100.0, start.z / 100.0);
    const cry::frame::cu::FVector dir = cry::frame::Swap(direction.x * length / 100.0, direction.y * length / 100.0,
                                                         direction.z * length / 100.0);
    const float o[3] = {static_cast<float>(org.X), static_cast<float>(org.Y), static_cast<float>(org.Z)};
    const float d[3] = {static_cast<float>(dir.X), static_cast<float>(dir.Y), static_cast<float>(dir.Z)};
    std::memcpy(params + kOrg, o, sizeof(o));
    std::memcpy(params + kDir, d, sizeof(d));
    std::memcpy(params + kObjTypes, &kinds, sizeof(std::int32_t));
    std::memcpy(params + kFlags, &kFlagsValue, sizeof(std::int32_t));
    void* hits = hit;
    std::memcpy(params + kHits, &hits, sizeof(hits));
    const std::int32_t one = 1;
    std::memcpy(params + kMaxHits, &one, sizeof(one));

    const int count = g_flatArgs ? reinterpret_cast<FlatRayWorldIntersectionFn>(query)(
                                       world, o, d, kinds, static_cast<unsigned>(kFlagsValue), hit, 1, nullptr,
                                       0, nullptr, 0, kNameTag, nullptr, g_caller)
                                 : reinterpret_cast<RayWorldIntersectionFn>(query)(world, params, kNameTag, g_caller);
    out.queried = true;
    float dist = 0;
    std::memcpy(&dist, hit, sizeof(dist));
    if (count <= 0 || !(dist >= 0.0f)) return out;
    out.hit = true;
    out.distance = std::min(dist * 100.0f, length);
    return out;
}

cam::LineHit Cast(void*, const math::Vec3& start, const math::Vec3& direction, float length) { return CastAt(kObjTypesValue, start, direction, length); }

}  // namespace

double AimDistance(const Vec3& eye, const Vec3& direction, double most) {
    constexpr std::int32_t kLiving = 8;
    constexpr double kOwnBodyCm = 50;
    if (!g_global) return most;
    const math::Vec3 start{static_cast<float>(eye.x + direction.x * kOwnBodyCm), static_cast<float>(eye.y + direction.y * kOwnBodyCm),
                           static_cast<float>(eye.z + direction.z * kOwnBodyCm)};
    const cam::LineHit hit = CastAt(kObjTypesValue | kLiving, start, {static_cast<float>(direction.x), static_cast<float>(direction.y), static_cast<float>(direction.z)},
                                    static_cast<float>(most * 100 - kOwnBodyCm));
    return hit.hit ? (hit.distance + kOwnBodyCm) / 100 : most;
}

void Widen(double cm) { g_sweep.settings.radius = static_cast<float>(g_radiusCm + cm); }

view::LeanQuery Install(const cameraunlock::memory::ModuleMap& module, const cry::PhysicalWorld& world, double radiusCm) {
    g_module = module;
    g_global = world.global;
    g_slot = world.slot;
    g_caller = world.caller;
    g_envOffset = world.envOffset;
    g_flatArgs = world.flatArgs;
    g_sweep.cast = &Cast;
    g_radiusCm = radiusCm;
    Widen(0);
    return {&cam::LineSweepTravelQuery, &g_sweep};
}

}  // namespace uht::crylean
