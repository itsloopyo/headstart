// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "maxfx_math.h"
#include "trace_groups.h"

namespace uht::maxfx::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

constexpr const wchar_t* kPhysics = L"X_PhysicalSimulationMFC.dll";
constexpr const wchar_t* kObjects = L"X_GameObjectsMFC.dll";

// Max Payne 2's unit is the metre (maxfx_math.h).
constexpr double kCmPerUnit = 100.0;

// Room for an X_LineSegment and an X_LineSegmentTestResult, which the game's
// own constructors and destructors fill and empty: no export gives their
// sizes. Max Payne 2's constructors write 0x2C and 0x20 bytes; the game keeps
// both in a 0x74-byte frame of its own.
constexpr std::size_t kObjectRoom = 0x100;

// Every member is thiscall; a __fastcall pointer takes `this` in ECX with EDX unused.
using GetInstanceFn = void*(__fastcall*)();
using GetWorldFn = void*(__fastcall*)(void* self, void* edx);
using SegmentFn = void*(__fastcall*)(void* self, void* edx, const float* start, const float* end);
using DestructFn = void(__fastcall*)(void* self, void* edx);
using FindFn = void(__fastcall*)(void* self, void* edx, void* result, const void* segment, std::uint32_t include, std::uint32_t exclude,
                                 const void* ignore, const void* ignoreToo);
using HasCollidedFn = bool(__fastcall*)(const void* self, void* edx);
using DistanceFn = float(__fastcall*)(const void* self, void* edx);
using NormalFn = const float*(__fastcall*)(const void* self, void* edx);

struct Context {
    GetInstanceFn simulation = nullptr;
    GetWorldFn world = nullptr;
    GetInstanceFn instance = nullptr;
    SegmentFn segment = nullptr;
    DestructFn segmentDone = nullptr;
    DestructFn result = nullptr;
    DestructFn resultDone = nullptr;
    FindFn find = nullptr;
    HasCollidedFn hasCollided = nullptr;
    DistanceFn distance = nullptr;
    NormalFn normal = nullptr;
    trace_groups::Groups groups;
    cam::LineSweep sweep;
    double profileRadiusCm = 0;
    double loggedRadiusCm = 0;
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
    // findClosestPointOfCollision reads the physics world unchecked
    // (0x10023b3c), and the world is there only while a level is: createWorld
    // makes it and freeWorld frees it.
    void* simulation = c.simulation();
    void* test = c.instance();
    if (!simulation || !test || !c.world(simulation, nullptr)) {
        Say("no level's physics world is up, so the lean is not kept out of walls");
        return out;
    }
    const V3 from = FromSharedDir({start.x / kCmPerUnit, start.y / kCmPerUnit, start.z / kCmPerUnit});
    const V3 dir = FromSharedDir({direction.x, direction.y, direction.z});
    const double reach = length / kCmPerUnit;
    const float a[3] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)};
    const float b[3] = {static_cast<float>(from.x + dir.x * reach), static_cast<float>(from.y + dir.y * reach),
                        static_cast<float>(from.z + dir.z * reach)};
    alignas(16) std::uint8_t segment[kObjectRoom];
    alignas(16) std::uint8_t result[kObjectRoom];
    c.segment(segment, nullptr, a, b);
    c.result(result, nullptr);
    c.find(test, nullptr, result, segment, c.groups.include, c.groups.exclude, nullptr, nullptr);
    out.queried = true;
    Say("the game's line test is asked about the lean");
    if (c.hasCollided(result, nullptr)) {
        out.hit = true;
        out.distance = static_cast<float>(c.distance(result, nullptr) * kCmPerUnit);
        const float* n = c.normal(result, nullptr);
        const cu::FVector shared = ToSharedDir({n[0], n[1], n[2]});
        out.normal = {static_cast<float>(shared.X), static_cast<float>(shared.Y), static_cast<float>(shared.Z)};
    }
    c.resultDone(result, nullptr);
    c.segmentDone(segment, nullptr);
    return out;
}

template <class Fn>
Fn Member(const char* symbol) {
    return reinterpret_cast<Fn>(game::Export(kPhysics, symbol));
}

}  // namespace

std::optional<uht::view::LeanQuery> Query(double radiusCm, std::string& why) {
    if (!GetModuleHandleW(kPhysics)) {
        why = "the game loads no X_PhysicalSimulationMFC.dll, whose line test the backend keeps the lean out of walls with";
        return std::nullopt;
    }
    const HMODULE objects = GetModuleHandleW(kObjects);
    if (!objects) {
        why = "the game loads no X_GameObjectsMFC.dll, whose crosshair trace gives the groups the lean's line meets";
        return std::nullopt;
    }
    std::string groupsWhy;
    const std::optional<trace_groups::Groups> groups = trace_groups::Find(reinterpret_cast<std::uintptr_t>(objects), groupsWhy);
    if (!groups) {
        why = "the crosshair's trace was not found, which gives the groups the lean's line meets: " + groupsWhy;
        return std::nullopt;
    }
    Context& c = g_context;
    c.groups = *groups;
    c.simulation = Member<GetInstanceFn>("?getInstance@X_PhysicalSimulation@@SIPAV1@XZ");
    c.world = Member<GetWorldFn>("?getWorld@X_PhysicalSimulation@@QAEPAVhkWorld@@XZ");
    c.instance = Member<GetInstanceFn>("?getInstance@X_LineSegmentTest@@SIPAV1@XZ");
    c.segment = Member<SegmentFn>("??0X_LineSegment@@QAE@ABV?$M_Vector3Template@M@@0@Z");
    c.segmentDone = Member<DestructFn>("??1X_LineSegment@@QAE@XZ");
    c.result = Member<DestructFn>("??0X_LineSegmentTestResult@@QAE@XZ");
    c.resultDone = Member<DestructFn>("??1X_LineSegmentTestResult@@QAE@XZ");
    c.find = Member<FindFn>(
        "?findClosestPointOfCollision@X_LineSegmentTest@@QAEXPAVX_LineSegmentTestResult@@ABVX_LineSegment@@IIPBVX_RigidBody@@2@Z");
    c.hasCollided = Member<HasCollidedFn>("?hasCollided@X_LineSegmentTestResult@@QBE_NXZ");
    c.distance = Member<DistanceFn>("?getCollisionDistance@X_LineSegmentTestResult@@QBEMXZ");
    c.normal = Member<NormalFn>("?getSurfaceNormal@X_LineSegmentTestResult@@QBEABV?$M_Vector3Template@M@@XZ");
    c.sweep.cast = &Cast;
    c.sweep.cast_context = &c;
    c.sweep.settings.radius = static_cast<float>(radiusCm);
    c.profileRadiusCm = radiusCm;
    c.loggedRadiusCm = radiusCm;
    log::Line("lean: to be kept %.0f cm out of the level by X_LineSegmentTest::findClosestPointOfCollision (%p), groups 0x%X less 0x%X, as the "
              "crosshair traces",
              radiusCm, reinterpret_cast<void*>(c.find), c.groups.include, c.groups.exclude);
    return uht::view::LeanQuery{&cam::LineSweepTravelQuery, &c.sweep};
}

void KeepNearPlaneOut(double nearUnits, double tanHalfH) {
    Context& c = g_context;
    double radius = c.profileRadiusCm;
    const bool readable = nearUnits > 0 && std::isfinite(nearUnits) && tanHalfH > 0 && std::isfinite(tanHalfH);
    if (readable) radius = std::max(radius, nearUnits * kCmPerUnit * std::sqrt(1 + 2 * tanHalfH * tanHalfH));
    else Say("the camera's near plane or field of view is not a number it can have, so the profile's radius is kept");
    c.sweep.settings.radius = static_cast<float>(radius);
    // The sights narrow the field of view over a few frames: logged once it has moved a centimetre.
    if (std::fabs(radius - c.loggedRadiusCm) < 1.0) return;
    c.loggedRadiusCm = radius;
    log::Line("lean: the eye is kept %.1f cm off walls (the profile asks %.1f; the near plane is %.3f units)", radius, c.profileRadiusCm,
              nearUnits);
}

}  // namespace uht::maxfx::lean
