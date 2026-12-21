// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_update.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>
#include <cameraunlock/memory/process_memory.h>

#include "dunia_eye_tracker.h"
#include "dunia_frame.h"
#include "dunia_lean_answer.h"
#include "dunia_vehicle_lean.h"

namespace uht::duniaupdate {
namespace {

namespace log = ::cameraunlock::logging;
namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
using dunia::frame::V3;

using UpdateFn = void(__fastcall*)(void* camera, float dt, std::uint32_t flags, void* r9);
using OwnerFn = void*(__fastcall*)(void* camera);
using BodyFn = void*(__fastcall*)(void* owner, std::uint32_t which);
using ColliderFn = void*(__fastcall*)(void* body);
using QueryFn = std::uintptr_t(__fastcall*)(void* world, const V3* start, const V3* segment, void* hits, const void* filter,
                                            void* ignored, std::uint32_t flags, bool b);
using FilterConstructFn = void(__fastcall*)(void* filter, std::uint32_t mask, std::uint32_t flags);
using CameraUpdateFn = void*(__fastcall*)(void* camera, float dt, std::uint32_t flags, void* r9);
using DestroyFn = void(__fastcall*)(void* object);

// An ask or an answer older than this belongs to a view no longer being built
// (a menu, a load).
constexpr ULONGLONG kFreshMs = 250;
// Longer than a hitch, so a slow frame does not ease the pose off and on.
constexpr ULONGLONG kPlayerCameraMs = 1000;
// The update casts this much further than the builder asked, so a wall the eye
// has walked toward since is still in the answer.
constexpr float kMarginCm = 50.0f;
// The seventh argument every camera call passes (dunia_ray_discovery.cpp).
constexpr std::uint32_t kFlags = 0x13;
// Which camera answers is logged this many times, to see how many the game updates.
constexpr int kCameraLogs = 12;

struct Ask {
    math::Vec3 start, direction;
    float distance = 0;
    std::uint64_t seq = 0;
    ULONGLONG at = 0;
};

struct Answer {
    dunia::lean::Answer cast;
    std::uint64_t seq = 0;
    ULONGLONG at = 0;
};

struct AimAsk {
    V3 eye, forward;
    float length = 0;
    ULONGLONG at = 0;
};

struct CastContext {
    void* world;
    void* ignored;
};

struct State {
    dunia::ray::Query q;
    UpdateFn update = nullptr;
    bool lean = false, sights = false, aim = false;
    std::optional<dunia::state::PvpRound> pvp;
    std::optional<dunia::vehicle::Cameras> vehicles;
    cam::LineSweep sweep;
    dunia::eyetracker::Hold eyeTracker;  // the camera update's thread

    std::atomic<ULONGLONG> playerAt{0};
    std::atomic<bool> sightsUp{false};
    std::atomic<dunia::state::Round> round{dunia::state::Round::Unknown};
    std::atomic<ULONGLONG> sightsAt{0};

    std::mutex lock;  // ask, answer, seq, hold
    dunia::vehicle::LeanHold hold;
    Ask ask;
    Answer answer;
    std::uint64_t seq = 0;

    std::atomic<std::uint64_t> answered{0};
    std::atomic<int> state{-1};
    std::atomic<bool> noNormalLogged{false};
    AimAsk aimAsk;                       // under lock
    std::optional<float> aimDistance;    // under lock
    ULONGLONG aimAt = 0;                 // under lock
    std::atomic<void*> lastCamera{nullptr};
    std::atomic<int> cameraLogs{0};
    log::LogLimit sightsLogs{16}, stateLogs{16}, blockedLogs{10}, eyeTrackerLogs{8}, roundLogs{16}, otherLogs{16};
    CameraUpdateFn cameraUpdate = nullptr;
    std::atomic<std::uintptr_t> otherCamera{0};  // the last one logged; 0 for the player's own
    // The builder's thread.
    ULONGLONG lastBlockedLog = 0;
    ULONGLONG firstUnanswered = 0;
};

State g;

// One line along `direction` (the shared frame, cm) through the game's world,
// leaving out the player's own collider.
cam::LineHit Cast(void* context, const math::Vec3& start, const math::Vec3& direction, float length) {
    const auto& c = *static_cast<const CastContext*>(context);
    // The shared frame is Dunia's with X and Y swapped, in cm (dunia_frame.h).
    const V3 from{start.y / 100.0f, start.x / 100.0f, start.z / 100.0f};
    const V3 dir{direction.y, direction.x, direction.z};
    const float metres = length / 100.0f;
    const V3 segment{dir.x * metres, dir.y * metres, dir.z * metres};
    alignas(16) std::array<std::uint8_t, dunia::ray::kMaxLocal> filter{};
    alignas(16) std::array<std::uint8_t, dunia::ray::kMaxLocal> hits{};
    reinterpret_cast<FilterConstructFn>(g.q.filterConstruct)(filter.data(), g.q.mask, 0);
    reinterpret_cast<QueryFn>(g.q.query)(c.world, &from, &segment, hits.data(), filter.data(), c.ignored, kFlags, false);
    const std::uint8_t* list = nullptr;
    std::uint32_t count = 0;
    std::memcpy(&list, hits.data(), sizeof(list));
    std::memcpy(&count, hits.data() + g.q.countAt, sizeof(count));
    count &= 0x7fffffff;
    // Each hit is the point, then the surface's unit normal (Far Cry 6: read
    // in play). The sweep holds a wall off by its radius over the slant the
    // normal gives; without one it measures the slant with casts beside it.
    float nearest = metres;
    V3 normal;
    bool picked = false;
    for (std::uint32_t i = 0; i < count; ++i) {
        V3 p;
        std::memcpy(&p, list + std::size_t{i} * g.q.stride, sizeof(p));
        const float along = std::max(0.0f, (p.x - from.x) * dir.x + (p.y - from.y) * dir.y + (p.z - from.z) * dir.z);
        if (along > nearest) continue;
        nearest = along;
        picked = true;
        if (g.q.stride >= 2 * sizeof(V3)) std::memcpy(&normal, list + std::size_t{i} * g.q.stride + sizeof(p), sizeof(normal));
    }
    const bool unit = picked && std::fabs(dunia::frame::Length(normal) - 1) < 1e-2;
    if (picked && !unit && !g.noNormalLogged.exchange(true))
        log::Line("lean: ERROR: the hit after its point holds no unit normal (%g %g %g); the sweep measures each wall's slant with more casts",
                  normal.x, normal.y, normal.z);
    reinterpret_cast<DestroyFn>(g.q.hitsDestroy)(hits.data());
    reinterpret_cast<DestroyFn>(g.q.filterDestroy)(filter.data());
    cam::LineHit hit;
    hit.queried = true;
    hit.hit = count > 0;
    hit.distance = nearest * 100.0f;
    if (unit) hit.normal = {normal.y, normal.x, normal.z};
    return hit;
}

// The world to cast through and the player's collider to leave out, as the
// camera update finds them for `owner`; none before the world is up.
std::optional<CastContext> ContextFor(void* owner) {
    void* world = *reinterpret_cast<void* const*>(g.q.world);
    if (!world) return std::nullopt;
    void* body = reinterpret_cast<BodyFn>(g.q.body)(owner, 0);
    return CastContext{world, body ? reinterpret_cast<ColliderFn>(g.q.collider)(body) : nullptr};
}

void NoteCamera(void* camera, void* owner, void* ignored) {
    if (g.lastCamera.exchange(camera) == camera) return;
    const int n = g.cameraLogs.fetch_add(1);
    if (n < kCameraLogs)
        log::Line("lean: camera %p (owner %p, the player's collider %p) answers the wall check on thread %lu", camera, owner, ignored,
                  GetCurrentThreadId());
    else if (n == kCameraLogs)
        log::Line("lean: the camera answering the wall check keeps changing; no longer logged");
}

void ReadSights(void* owner) {
    const bool up = static_cast<const std::uint8_t*>(owner)[*g.q.sights] != 0;
    if (g.sightsUp.exchange(up) != up) {
        if (const char* tail = g.sightsLogs.Take()) log::Line("ads: the sights are %s%s", up ? "up" : "down", tail);
    }
    g.sightsAt.store(GetTickCount64(), std::memory_order_relaxed);
}

void ReadRound() {
    using dunia::state::Round;
    static const cameraunlock::memory::ProcessMemory mem;
    const Round round = dunia::state::Read(mem, *g.pvp);
    if (g.round.exchange(round, std::memory_order_relaxed) == round) return;
    if (const char* tail = g.roundLogs.Take())
        log::Line("gate: %s%s",
                  round == Round::Yes  ? "the game is in a PvP round"
                  : round == Round::No ? "the game is not in a PvP round"
                                       : "the game's state does not read, so it counts as a PvP round",
                  tail);
}

void CheckLean(void* camera, void* owner) {
    Ask ask;
    {
        std::lock_guard<std::mutex> hold(g.lock);
        ask = g.ask;
    }
    if (!ask.seq || ask.seq == g.answered.load(std::memory_order_relaxed) || GetTickCount64() - ask.at > kFreshMs) return;
    std::optional<CastContext> context = ContextFor(owner);
    if (!context) return;
    NoteCamera(camera, owner, context->ignored);

    cam::LineSweep sweep = g.sweep;
    sweep.cast_context = &*context;
    const float reach = ask.distance + kMarginCm;
    const cam::LeanObstruction hit = cam::LineSweepTravelQuery(&sweep, ask.start, ask.direction, reach);
    Answer a;
    a.cast.start = ask.start;
    a.cast.direction = ask.direction;
    a.cast.blocked = hit.blocked;
    a.cast.distance = hit.blocked ? hit.distance : 0.0f;
    a.cast.reach = reach;
    a.seq = ask.seq;
    a.at = GetTickCount64();
    {
        std::lock_guard<std::mutex> hold(g.lock);
        g.answer = a;
        g.hold.Answered();
    }
    g.answered.store(ask.seq, std::memory_order_relaxed);
}

// The shot's line the view last asked for, one cast down it.
void TraceAim(void* owner) {
    AimAsk ask;
    {
        std::lock_guard<std::mutex> hold(g.lock);
        ask = g.aimAsk;
    }
    if (!ask.at || GetTickCount64() - ask.at > kFreshMs) return;
    std::optional<CastContext> context = ContextFor(owner);
    if (!context) return;
    // The shared frame is Dunia's with X and Y swapped, in cm (dunia_frame.h).
    const math::Vec3 start{ask.eye.y * 100.0f, ask.eye.x * 100.0f, ask.eye.z * 100.0f};
    const math::Vec3 direction{ask.forward.y, ask.forward.x, ask.forward.z};
    const cam::LineHit hit = Cast(&*context, start, direction, ask.length * 100.0f);
    const float distance = hit.hit ? hit.distance / 100.0f : ask.length;
    std::lock_guard<std::mutex> hold(g.lock);
    g.aimDistance = distance;
    g.aimAt = GetTickCount64();
}

void HoldEyeTracker() {
    auto* tracker = *reinterpret_cast<std::uint8_t* const*>(g.q.eyeTracker->global);
    if (!tracker) return;
    const auto change = g.eyeTracker.Update(tracker + g.q.eyeTracker->active, view::TrackingEnabled());
    if (change == dunia::eyetracker::Change::None) return;
    const char* tail = g.eyeTrackerLogs.Take();
    if (!tail) return;
    if (change == dunia::eyetracker::Change::Off)
        log::Line("eye tracker: the game's own eye tracking is off while head tracking is on, as it can aim at your gaze%s", tail);
    else
        log::Line("eye tracker: head tracking is off, so the game's own eye tracking is back as its options have it%s", tail);
}

// What was asked and answered from the camera before is of another eye.
void UseCamera(bool vehicle) {
    std::lock_guard<std::mutex> hold(g.lock);
    if (!g.hold.Use(vehicle, GetTickCount64())) return;
    g.ask = {};
    g.answer = {};
    g.aimAsk = {};
    g.aimDistance.reset();
}

// Every camera's update runs this one, the player's own included, which
// UpdateDetour answers for.
void* __fastcall CameraUpdateDetour(void* camera, float dt, std::uint32_t flags, void* r9) {
    void* result = g.cameraUpdate(camera, dt, flags, r9);
    const auto vtable = *static_cast<const std::uintptr_t*>(camera);
    const auto kind = dunia::vehicle::KindOf(*g.vehicles, vtable, static_cast<const std::uint8_t*>(camera)[g.vehicles->active]);
    if (kind == dunia::vehicle::Kind::Idle || kind == dunia::vehicle::Kind::Pawn) return result;
    const bool vehicle = kind == dunia::vehicle::Kind::Vehicle;
    if (vehicle) {
        if (g.q.eyeTracker) HoldEyeTracker();
        UseCamera(true);
        if (g.pvp) ReadRound();
        g.playerAt.store(GetTickCount64(), std::memory_order_relaxed);
    }
    if (g.otherCamera.exchange(vtable, std::memory_order_relaxed) != vtable)
        if (const char* tail = g.otherLogs.Take())
            log::Line("gate: a camera other than the player's own is in use, %s (vtable %lld bytes from the cameras' update)%s",
                      vehicle ? "a vehicle's, which counts as play" : "which does not count as play",
                      static_cast<long long>(vtable - g.vehicles->update), tail);
    return result;
}

void __fastcall UpdateDetour(void* camera, float dt, std::uint32_t flags, void* r9) {
    if (g.q.eyeTracker) HoldEyeTracker();
    g.update(camera, dt, flags, r9);
    // The update skips a camera whose live byte is clear before it asks for the owner.
    if (static_cast<const std::uint8_t*>(camera)[g.q.live] == 0) return;
    void* owner = reinterpret_cast<OwnerFn>(g.q.owner)(camera);
    if (!owner) return;
    g.otherCamera.store(0, std::memory_order_relaxed);
    UseCamera(false);
    if (g.pvp) ReadRound();
    g.playerAt.store(GetTickCount64(), std::memory_order_relaxed);
    if (g.sights) ReadSights(owner);
    if (g.lean) CheckLean(camera, owner);
    if (g.aim) TraceAim(owner);
}

void Note(int state) {
    if (g.state.exchange(state) == state) return;
    const char* tail = g.stateLogs.Take();
    if (!tail) return;
    if (state == 1) log::Line("lean: the camera update answers the wall check; the lean is kept out of walls%s", tail);
    else if (state == 2) log::Line("lean: a vehicle's camera is in use, whose walls are not checked; the lean is brought to zero and held there%s", tail);
    else log::Line("lean: the camera update has not answered the wall check for %llu ms; the lean is not kept out of walls%s", kFreshMs, tail);
}

// The builder's ask, answered from what the camera update last cast: a wall
// along the same way, moved by how far the eye has come along it since.
cam::LeanObstruction Asked(void*, const math::Vec3& start, const math::Vec3& direction, float maxDistance) {
    const ULONGLONG now = GetTickCount64();
    Answer a;
    std::optional<float> held;
    {
        std::lock_guard<std::mutex> hold(g.lock);
        g.ask = {start, direction, maxDistance, ++g.seq, now};
        a = g.answer;
        held = g.hold.Allowed(start, maxDistance, now);
    }
    if (held) {
        g.firstUnanswered = 0;
        Note(2);
        return {true, true, *held};
    }
    if (!a.seq || now - a.at > kFreshMs) {
        // A lean that starts is answered from the next update; only asks
        // left unanswered that long mean the update has stopped.
        if (now - g.firstUnanswered >= kFreshMs && g.firstUnanswered) Note(0);
        if (!g.firstUnanswered) g.firstUnanswered = now;
        return {};
    }
    g.firstUnanswered = 0;
    Note(1);
    const cam::LeanObstruction out = dunia::lean::Reuse(a.cast, start, direction, maxDistance);
    if (out.blocked && out.distance < maxDistance && maxDistance >= 1.0f && now - g.lastBlockedLog >= 1000) {
        g.lastBlockedLog = now;
        if (const char* tail = g.blockedLogs.Take()) log::Line("lean: a wall %.1f cm along the lean, %.1f cm asked for%s", out.distance, maxDistance, tail);
    }
    return out;
}

}  // namespace

std::string Install(const dunia::ray::Query& query, const Options& options) {
    if (options.sights && !query.sights) throw std::runtime_error("the sights are to be read, and the camera update reads no sights byte");
    if ((options.leanRadiusCm || options.aim) && !query.uncastable.empty())
        throw std::runtime_error("the camera update is to cast, and " + query.uncastable);
    g.q = query;
    g.sweep.cast = &Cast;
    if (options.leanRadiusCm) g.sweep.settings.radius = static_cast<float>(*options.leanRadiusCm);
    g.lean = options.leanRadiusCm.has_value();
    g.sights = options.sights;
    g.aim = options.aim;
    g.pvp = options.pvp;
    cameraunlock::hooks::InstallHookOrThrow(query.update, &UpdateDetour, &g.update, "the camera update");
    std::string noVehicles;
    if (options.vehicles) {
        g.vehicles = options.vehicles;
        try {
            cameraunlock::hooks::InstallHookOrThrow(options.vehicles->update, &CameraUpdateDetour, &g.cameraUpdate, "the cameras' own update");
        } catch (const std::runtime_error& e) {
            noVehicles = e.what();
        }
    }
    if (g.lean) log::Line("lean: the camera update casts the wall check the view asks for, swept %.0f cm wide", *options.leanRadiusCm);
    if (g.sights) log::Line("ads: the sights byte at +0x%x of the camera's owner is read after each camera update", *query.sights);
    if (g.aim) log::Line("reticle: the camera update traces the shot's line for the crosshair");
    return noVehicles;
}

view::LeanQuery Lean() {
    if (!g.lean) return {};
    return {&Asked, nullptr};
}

void NoteLean(float cm) {
    std::lock_guard<std::mutex> hold(g.lock);
    g.hold.Leaned(cm, GetTickCount64());
}

bool PlayerCameraUpdating() {
    return GetTickCount64() - g.playerAt.load(std::memory_order_relaxed) <= kPlayerCameraMs;
}

bool PvpRound() { return g.pvp && g.round.load(std::memory_order_relaxed) != dunia::state::Round::No; }

bool SightsUp() {
    return g.sightsUp.load(std::memory_order_relaxed) && GetTickCount64() - g.sightsAt.load(std::memory_order_relaxed) <= kFreshMs;
}

void AskAim(const V3& eye, const V3& forward, float lengthM) {
    if (!g.aim) return;
    std::lock_guard<std::mutex> hold(g.lock);
    g.aimAsk = {eye, forward, lengthM, GetTickCount64()};
}

std::optional<float> AimDistance() {
    if (!g.aim) return std::nullopt;
    std::lock_guard<std::mutex> hold(g.lock);
    if (!g.aimDistance || GetTickCount64() - g.aimAt > kFreshMs) return std::nullopt;
    return g.aimDistance;
}

}  // namespace uht::duniaupdate
