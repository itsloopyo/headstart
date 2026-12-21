// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <Windows.h>

#include <atomic>
#include <cstring>
#include <string>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_hold.h"
#include "dawn_math.h"
#include "feature_log.h"
#include "view.h"

namespace uht::dawn::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

// The closest-hit query's input and output, filled in as the game's own
// callers fill them (ZEnvironmentalQuery_RayCastClosestHit's query and the
// menu's ray, read in v1.19), at the places found::QueryLayout reads off the
// game's code: the line's two ends as x, y, z, 1 in metres, one row after
// the other; the mask of the layers it meets; the flag bytes as the game
// stores them; the rest zero. The output's fraction is 1 before the call and
// its list empty and inline (its word's inline bit set) with its end -1.
// After the call the reference to what was hit is let go of as the game's
// callers do, and the normal read where the game reads it. The game calls
// the query from many threads at once (probe runs e2 and e3), so the render
// thread is one more.
constexpr std::size_t kInputBytes = found::kQueryInputBytes, kOutputBytes = found::kQueryOutputBytes;

using ClosestHitFn = bool (*)(std::uintptr_t manager, void* input, void* output);
using ReleaseFn = void (*)(void* reference, void* held);

struct Context {
    // Set once the game has built its collision manager (Found).
    std::atomic<std::uintptr_t> manager{0};
    std::atomic<ClosestHitFn> closestHit{nullptr};
    // Set before closestHit is.
    found::QueryLayout layout;
    ReleaseFn release = nullptr;
    std::uint32_t layers = 0;
    cam::LineSweep sweep;
    std::atomic<bool> stopped{false};
    std::atomic<bool> loggedBadFraction{false};
    // Casts in a row whose answer lay before the line's start.
    std::atomic<int> badFractions{0};
    // The profile names the crosshair, so a stop is reported as failed; set before closestHit is.
    bool crosshairHolds = false;
};

Context g_context;
// The game has yet to build the collision manager (AwaitManager).
std::atomic<bool> g_awaitingManager{false};

// Casts one line, the output left in `output`; whether it met something. The manager is the module's own global and
// closestHit the slot of its vtable discovery read, so the call is made as the game makes it.
bool CastLine(ClosestHitFn closestHit, std::uintptr_t manager, const found::QueryLayout& q, std::uint32_t layers, const float from[3],
              const float to[3], std::uint8_t (&output)[kOutputBytes]) {
    alignas(16) std::uint8_t input[kInputBytes] = {};
    const float ends[8] = {from[0], from[1], from[2], 1.f, to[0], to[1], to[2], 1.f};
    std::memcpy(input + q.ends, ends, sizeof ends);
    std::memcpy(input + q.mask, &layers, 4);
    std::memcpy(input + q.flags, &found::kQueryFlagsWord, sizeof found::kQueryFlagsWord);
    const float one = 1.f;
    std::memcpy(output + q.fraction, &one, 4);
    const std::uint64_t none = ~0ull;
    std::memcpy(output + q.listEnd, &none, 8);
    std::memcpy(output + q.listWord, &q.listInline, 4);
    return closestHit(manager, input, output);
}

// Lets go of the reference the query left in the output, as the game's
// callers do; false, with nothing called, when what it holds does not read.
bool LetGo(ReleaseFn release, std::uint8_t* reference) {
    void* held;
    std::memcpy(&held, reference, sizeof held);
    if (!held) return true;
    std::uintptr_t first = 0;
    if (!cameraunlock::memory::SafeRead(reinterpret_cast<std::uintptr_t>(held), first)) return false;
    release(reference, held);
    std::memset(reference, 0, sizeof held);
    return true;
}

// Whether the output's list is still its own inline one. The game frees a
// list the query allocated; the backend has no way to.
bool ListIsInline(const found::QueryLayout& q, const std::uint8_t (&output)[kOutputBytes]) {
    std::uint32_t listWord;
    std::uint64_t list;
    std::memcpy(&listWord, output + q.listWord, 4);
    std::memcpy(&list, output + q.list, 8);
    return (listWord & q.listInline) || list == 0;
}

// A line met at its start: the lean goes no further.
cam::LineHit Blocked() {
    cam::LineHit out;
    out.queried = true;
    out.hit = true;
    return out;
}

// From the next frame the view hands the applier no query and the crosshair
// no aim.
void Stop(Context& c, const std::string& why) {
    c.stopped.store(true, std::memory_order_relaxed);
    log::Line("rays: %s, so the engine's ray query is not called again", why.c_str());
    if (c.sweep.cast) feature::Off("lean-collision", why);
    if (c.crosshairHolds) uht::hold::Missing("crosshair", "the engine's ray query, which traces the aim, stopped: " + why);
    else feature::Off("crosshair", why + ": the crosshair stays where the game put it");
    uht::hold::Missing("weapon-view", "the engine's ray query, which finds what the gun is held on, stopped: " + why);
}

// Casts one line through the collision manager. Something: it met something
// `fraction` of the way along, on a surface facing `normal` (zero when the
// game's code gave no normal's place). Failed: the call handed back what the
// backend cannot take, and the query stops.
Met CastChecked(Context& c, std::uint32_t layers, const float from[3], const float to[3], float& fraction, float (&normal)[3]) {
    const ClosestHitFn closestHit = c.closestHit.load(std::memory_order_acquire);
    const std::uintptr_t manager = c.manager.load(std::memory_order_relaxed);
    alignas(16) std::uint8_t output[kOutputBytes] = {};
    const bool hit = CastLine(closestHit, manager, c.layout, layers, from, to, output);
    if (!LetGo(c.release, output + c.layout.owned)) {
        Stop(c, "what the engine's ray query met does not read, so it is not let go of");
        return Met::Failed;
    }
    if (!ListIsInline(c.layout, output)) {
        Stop(c, "the engine's ray query handed back a list of its own, which the backend cannot free");
        return Met::Failed;
    }
    if (!hit) {
        c.badFractions.store(0, std::memory_order_relaxed);
        return Met::Nothing;
    }
    std::memcpy(&fraction, output + c.layout.fraction, 4);
    if (c.layout.normal) std::memcpy(normal, output + *c.layout.normal, sizeof normal);
    // One answer off the line fails its cast; kBadFractionsToStop in a row is a layout the
    // backend reads wrong, and the query stops.
    constexpr int kBadFractionsToStop = 100;
    if (!(fraction >= 0.f)) {
        if (!c.loggedBadFraction.exchange(true, std::memory_order_relaxed))
            log::Line("rays: the engine's ray query met something %f of the way along the line; that cast counts as failed", fraction);
        if (c.badFractions.fetch_add(1, std::memory_order_relaxed) + 1 >= kBadFractionsToStop)
            Stop(c, "the engine's ray query met something before the line's start on " + std::to_string(kBadFractionsToStop) + " casts in a row");
        return Met::Failed;
    }
    c.badFractions.store(0, std::memory_order_relaxed);
    // It reports a hit just past the line's end as a hit (1.0013 at a wall
    // in rig run e5): beyond the line is clear of it.
    if (fraction > 1.f) return Met::Nothing;
    return Met::Something;
}

// The shared frame is in centimetres with Y mirrored (dawn_math.h); the world in metres.
cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    Context& c = *static_cast<Context*>(context);
    if (c.stopped.load(std::memory_order_relaxed)) return Blocked();
    // A load may be taking the world apart; nobody sees the lean go.
    if (view::Loading()) return Blocked();
    const float from[3] = {static_cast<float>(start.x / kCmPerMetre), static_cast<float>(-start.y / kCmPerMetre),
                           static_cast<float>(start.z / kCmPerMetre)};
    const float metres = static_cast<float>(length / kCmPerMetre);
    const float to[3] = {from[0] + direction.x * metres, from[1] - direction.y * metres, from[2] + direction.z * metres};
    float fraction = 0, normal[3] = {};
    const Met met = CastChecked(c, c.layers, from, to, fraction, normal);
    // This frame's lean is held where it is.
    if (met == Met::Failed) return Blocked();
    cam::LineHit out;
    out.queried = true;
    if (met == Met::Nothing) return out;
    out.hit = true;
    out.distance = fraction * length;
    out.normal = {normal[0], -normal[1], normal[2]};
    return out;
}

}  // namespace

bool Ready() { return g_context.closestHit.load(std::memory_order_acquire) && !g_context.stopped.load(std::memory_order_relaxed); }

uht::view::LeanQuery Query(std::uint32_t layers, double radiusCm) {
    g_context.layers = layers;
    g_context.sweep.cast = &Cast;
    g_context.sweep.cast_context = &g_context;
    g_context.sweep.settings.radius = static_cast<float>(radiusCm);
    return {&cam::LineSweepTravelQuery, &g_context.sweep};
}

void Found(std::uintptr_t moduleBase, const found::Rays& rays, bool crosshair, bool crosshairHolds) {
    g_context.crosshairHolds = crosshairHolds;
    const std::uintptr_t manager = moduleBase + rays.manager;
    const auto* table = *reinterpret_cast<const std::uintptr_t* const*>(manager);
    g_context.manager.store(manager, std::memory_order_relaxed);
    g_context.layout = rays.layout;
    g_context.release = reinterpret_cast<ReleaseFn>(moduleBase + rays.layout.release);
    g_context.closestHit.store(reinterpret_cast<ClosestHitFn>(table[rays.closestHit]), std::memory_order_release);
    if (crosshair) {
        uht::hold::Installed("crosshair");
    }
    if (!g_context.sweep.cast) return;
    log::Line("lean: kept %.0f cm out of collision layers %08X through the collision manager's slot %d", g_context.sweep.settings.radius,
              g_context.layers, rays.closestHit);
    feature::On("lean-collision");
}

void AwaitManager(bool awaiting) { g_awaitingManager.store(awaiting, std::memory_order_release); }

Met Aim(const V3& eye, const V3& forward, double rangeM, std::uint32_t layers, double& distanceM) {
    Context& c = g_context;
    if (view::Loading()) return Met::Failed;
    if (g_awaitingManager.load(std::memory_order_acquire))
        uht::hold::Waiting("crosshair", "the game has not built its collision manager yet, which traces the aim");
    if (!Ready()) return Met::Failed;
    const float from[3] = {static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.z)};
    const float to[3] = {static_cast<float>(eye.x + forward.x * rangeM), static_cast<float>(eye.y + forward.y * rangeM),
                         static_cast<float>(eye.z + forward.z * rangeM)};
    float fraction = 0, normal[3] = {};
    const Met met = CastChecked(c, layers, from, to, fraction, normal);
    if (met == Met::Something) distanceM = fraction * rangeM;
    return met;
}

}  // namespace uht::dawn::lean
