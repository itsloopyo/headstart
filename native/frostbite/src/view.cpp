// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>

#include <cameraunlock/gating/clock_gate.h>
#include <cameraunlock/hooks/code_patch.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "aim.h"
#include "character_head.h"
#include "fb_math.h"
#include "first_person.h"
#include "game_state.h"
#include "hud.h"
#include "light.h"
#include "pose_applier.h"
#include "ray.h"

namespace uht::frostbite::view {
namespace {

namespace gating = ::cameraunlock::gating;
namespace log = ::cameraunlock::logging;
namespace code_patch = ::cameraunlock::hooks::code_patch;

using SetupFn = std::uintptr_t(__fastcall*)(void* slot, std::uintptr_t viewId, void* context, const std::uint8_t* desc,
                                            const float* cull, const float* view);

// The copies handed to the setup are on the stack: the largest block the backend takes.
constexpr std::uint32_t kMaxBlockBytes = 0x200;
// The views a frame queues are noted for this long after the first one is posed.
constexpr std::uint64_t kNoteViewsMs = 10000;
// A primary view not queued for this long is given up, and the next view queued becomes the primary.
constexpr std::uint64_t kPrimaryLostMs = 2000;
// First person hands the view back to the game's camera only once its clock has been stopped this long: in play the
// clock stands still for 170 to 330 ms several times a minute at a rig's frame rate (run f3, 2026-11-25), and each
// would otherwise cut to the game's camera and back.
constexpr std::uint64_t kFirstPersonStoppedMs = 500;
// The view setup's threads are logged as they are first seen, up to this many.
constexpr std::size_t kThreadsLogged = 8;

// Written only from the view setup, under `lock`. The setup runs on whichever of the game's job
// threads picks up the frame: rig runs sweep-rig-tp d2 and d3 saw seven threads call it at the
// content warning and the menu, each about 28 times a second, all for view 0 and one camera.
// dead-space-headtracking src/camera_hook.cpp:38 takes it to be one renderer thread.
struct State {
    SRWLOCK lock = SRWLOCK_INIT;
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    SetupFn setup = nullptr;
    std::uint32_t blockBytes = 0;
    // Each block keeps its transform twice; the second starts this many floats in.
    std::size_t secondTransform = 0;
    std::uint32_t descFovY = 0;
    std::optional<found::Planes> planes;
    float nearM = 0, farM = 0;
    bool loggedPlanes = false;
    log::LogLimit planesLogged{4};
    const float* clock = nullptr;
    gating::ClockGate gate;
    gating::ClockState clockState = gating::ClockState::Stopped;
    // Asked once for each primary view.
    game_state::Playing playing = game_state::Playing::Yes;
    std::uint64_t stoppedSinceMs = 0;
    std::set<DWORD> threads;
    std::string lastHeld;
    std::atomic<bool> failed{false};
    bool loggedFirst = false;
    std::uint64_t firstPosedMs = 0;
    std::set<std::uint16_t> views;
    double fovDeg = 0;
    // The first view the queue loop hands over is the one the head pose is computed for; every other
    // view is moved rigidly with it, as its cull block is, so it keeps where it sits relative to the
    // drawn view.
    bool havePrimary = false;
    std::uint16_t primary = 0;
    std::uint64_t primarySeenMs = 0;
    bool primaryPosed = false;
    Camera primaryClean{}, primaryDrawn{};
};
State* g = nullptr;

using QueueViewsFn = std::uintptr_t(__fastcall*)(void* views, const std::uint8_t* times);
QueueViewsFn g_queueViews = nullptr;
// The times of the frame whose views this thread is queueing. The view setup runs inside the queue loop, on its thread.
thread_local const std::uint8_t* t_times = nullptr;

std::uintptr_t __fastcall QueueViews(void* views, const std::uint8_t* times) {
    const std::uint8_t* const outer = t_times;
    t_times = times;
    const std::uintptr_t result = g_queueViews(views, times);
    t_times = outer;
    return result;
}

// Nothing when the view is set up outside the queue loop.
std::optional<FrameTimes> Times() {
    if (!t_times) return std::nullopt;
    FrameTimes t;
    std::memcpy(&t.tick, t_times + found::kTimesTick, sizeof(t.tick));
    std::memcpy(&t.fraction, t_times + found::kTimesFraction, sizeof(t.fraction));
    return t;
}

std::string Held() {
    switch (g->clockState) {
        case gating::ClockState::Stopped: return "the game clock is stopped (a menu, paused or loading)";
        case gating::ClockState::Warming: return "the game clock has only just started again";
        case gating::ClockState::Running:
            return game_state::Holds(g->playing, config::CutscenesTracked());
    }
    throw std::logic_error("the clock gate returned a state the backend does not know");
}

std::string HeldAndNoted() {
    std::string held = Held();
    if (held != g->lastHeld) {
        if (held.empty()) log::Line("view: the head pose applies");
        else log::Line("view: the head pose is held off: %s", held.c_str());
        g->lastHeld = held;
    }
    return held;
}

void NoteView(std::uint16_t id) {
    if (!g->views.insert(id).second) return;
    log::Line("view: the frame queues view %u", static_cast<unsigned>(id));
}

void LogFirst(const Camera& c, const Rot& r) {
    if (g->loggedFirst) return;
    g->loggedFirst = true;
    log::Line("view: first view: left (%.3f %.3f %.3f) up (%.3f %.3f %.3f) dir (%.3f %.3f %.3f) at (%.2f %.2f %.2f), "
              "(left x up) . dir = %.3f; pitch %.1f yaw %.1f roll %.1f; %.1f degrees up and down",
              c.left.x, c.left.y, c.left.z, c.up.x, c.up.y, c.up.z, c.dir.x, c.dir.y, c.dir.z, c.pos.x, c.pos.y, c.pos.z,
              nd::Dot(nd::Cross(c.left, c.up), c.dir), r.pitch, r.yaw, r.roll, g->fovDeg);
}

// Logs the near and far planes the description gives the view the head pose is computed for: first, and again when
// the near plane moves by a millimetre or the far plane by a metre.
void NotePlanes(std::uint16_t id, const std::uint8_t* desc) {
    if (!g->planes) return;
    float nearM, farM;
    std::memcpy(&nearM, desc + g->planes->descNear, sizeof(nearM));
    std::memcpy(&farM, desc + g->planes->descFar, sizeof(farM));
    if (g->loggedPlanes && std::fabs(nearM - g->nearM) < 0.001f && std::fabs(farM - g->farM) < 1.0f) return;
    g->loggedPlanes = true;
    g->nearM = nearM;
    g->farM = farM;
    if (const char* tail = g->planesLogged.Take())
        log::Line("view: the game's description of view %u gives its near plane as %.3f m and its far plane as %.1f m (0 or less leaves a plane "
                  "to the game's settings)%s",
                  static_cast<unsigned>(id), nearM, farM, tail);
}

void CarryBlocks(float* cull, float* view, const Camera& clean, const Camera& drawn) {
    for (float* m : {view, view + g->secondTransform, cull, cull + g->secondTransform}) WriteTransform(Carry(ReadTransform(m), clean, drawn), m);
}

// Puts the head pose on the copies of one request's blocks; false when no pose applies.
bool Pose(std::uint16_t id, const std::uint8_t* desc, float* cull, float* view, std::uint64_t now) {
    if (g->havePrimary && id != g->primary && now - g->primarySeenMs >= kPrimaryLostMs) {
        log::Line("view: view %u has not been queued for %llu ms; choosing the primary view again", static_cast<unsigned>(g->primary),
                  static_cast<unsigned long long>(now - g->primarySeenMs));
        g->havePrimary = false;
        g->primaryPosed = false;
    }
    if (!g->havePrimary) {
        g->havePrimary = true;
        g->primary = id;
        log::Line("view: view %u is the one the head pose is computed for", static_cast<unsigned>(id));
    }
    if (id == g->primary) g->primarySeenMs = now;
    if (id != g->primary) {
        if (!g->primaryPosed) return false;
        CarryBlocks(cull, view, g->primaryClean, g->primaryDrawn);
        return true;
    }
    g->primaryPosed = false;
    const Camera clean = ReadTransform(view + g->secondTransform);
    float fovY;
    std::memcpy(&fovY, desc + g->descFovY, sizeof(fovY));
    g->fovDeg = fovY * nd::kDegPerRad;
    NotePlanes(id, desc);
    Vec3 location{};
    Rot rotation{};
    nd::ToShared(clean, location, rotation);
    LogFirst(clean, rotation);
    // The gun's own state says when it is raised (aim.h). The FOV does not: it narrows from about 55 to between 45 and
    // 50 degrees as the camera settles after every load, with no weapon up (rig run r4, 2026-11-12).
    // Warming holds the head pose while the camera settles; it is not a menu, so first person stays at the eye.
    if (g->clockState != gating::ClockState::Stopped) g->stoppedSinceMs = 0;
    else if (!g->stoppedSinceMs) g->stoppedSinceMs = now;
    const bool stopped = g->stoppedSinceMs && now - g->stoppedSinceMs >= kFirstPersonStoppedMs;
    g->playing = game_state::Now();
    ray::Rest(g->clockState == gating::ClockState::Stopped);
    // First person waits until a cutscene ends, whatever CutsceneTracking says.
    const bool moved = fp::Installed() && fp::Frame(clean, Times(), g->fovDeg, stopped ? Held() : game_state::Holds(g->playing, false), location, rotation);
    const Vec3 unleaned = location;
    g->applier->Compute(id, location, rotation, g->fovDeg, HeldAndNoted, g->lean,
                        aim::Installed() ? std::function<bool()>(&aim::Raised) : std::function<bool()>());
    if (moved) fp::KeepOutOfHead(unleaned, location);
    pose::HeadPose head;
    const bool applied = g->applier->Last(head);
    character_head::Frame(applied ? &head : nullptr, fp::EyeShare());
    if (!applied && !moved) {
        light::NoteView(clean, clean);
        hud::Still();
        return false;
    }
    const Camera drawn = nd::FromShared(location, rotation);
    light::NoteView(clean, drawn);
    hud::Frame(desc, fovY, clean, drawn);
    CarryBlocks(cull, view, clean, drawn);
    g->primaryClean = clean;
    g->primaryDrawn = drawn;
    g->primaryPosed = true;
    return true;
}

// Holds an SRW lock exclusively for its scope.
class Exclusive {
public:
    explicit Exclusive(SRWLOCK& lock) : lock_(lock) { AcquireSRWLockExclusive(&lock_); }
    ~Exclusive() { ReleaseSRWLockExclusive(&lock_); }
    Exclusive(const Exclusive&) = delete;
    Exclusive& operator=(const Exclusive&) = delete;

private:
    SRWLOCK& lock_;
};

std::uintptr_t __fastcall Setup(void* slot, std::uintptr_t viewId, void* context, const std::uint8_t* desc, const float* cull,
                                const float* view) {
    if (g->failed) return g->setup(slot, viewId, context, desc, cull, view);
    alignas(16) float posedCull[kMaxBlockBytes / sizeof(float)];
    alignas(16) float posedView[kMaxBlockBytes / sizeof(float)];
    bool posed = false;
    {
        Exclusive hold(g->lock);
        if (!g->failed) {
            try {
                const auto id = static_cast<std::uint16_t>(viewId);
                const DWORD thread = GetCurrentThreadId();
                if (g->threads.size() < kThreadsLogged && g->threads.insert(thread).second)
                    log::Line("view: the view setup is called on thread %lu (view %u)%s", thread, static_cast<unsigned>(id),
                              g->threads.size() == kThreadsLogged ? "; further threads are not logged" : "");
                const std::uint64_t now = GetTickCount64();
#ifdef UHT_DEV_INPUT
                {
                    static std::uint64_t windowMs = 0;
                    static std::map<DWORD, std::map<unsigned, unsigned>> calls;
                    static std::map<std::string, unsigned> places;
                    ++calls[thread][id];
                    {
                        const Camera c = ReadTransform(view + g->secondTransform);
                        char place[96];
                        std::snprintf(place, sizeof place, "(%.2f %.2f %.2f dir %.2f %.2f %.2f)", c.pos.x, c.pos.y, c.pos.z, c.dir.x, c.dir.y, c.dir.z);
                        if (places.size() < 8 || places.count(place)) ++places[place];
                    }
                    if (!windowMs) windowMs = now;
                    if (now - windowMs >= 5000) {
                        std::string line;
                        for (const auto& [t, ids] : calls) {
                            line += " thread " + std::to_string(t) + ":";
                            for (const auto& [v, n] : ids) line += " view " + std::to_string(v) + " x" + std::to_string(n);
                        }
                        line += "; cameras:";
                        for (const auto& [at, n] : places) line += " " + at + " x" + std::to_string(n);
                        log::Line("probe: view setup calls in %llu ms:%s", static_cast<unsigned long long>(now - windowMs), line.c_str());
                        calls.clear();
                        places.clear();
                        windowMs = now;
                    }
                }
#endif
                // The gate is stepped on every call, tracking on or off, so a load that happens while tracking is off still starts
                // the long warmup (dead-space-headtracking src/camera_hook.cpp:84-85 updates it on every call too).
                const float clock = *g->clock;
#ifdef UHT_DEV_INPUT
                const gating::ClockState wasState = g->clockState;
#endif
                g->clockState = g->gate.Update(clock, now);
#ifdef UHT_DEV_INPUT
                {
                    static float lastClock = 0;
                    static std::uint64_t changedMs = 0, stoppedMs = 0;
                    static unsigned callsSinceChange = 0, callsStopped = 0;
                    if (clock != lastClock) {
                        lastClock = clock;
                        changedMs = now;
                        callsSinceChange = 0;
                    } else {
                        ++callsSinceChange;
                    }
                    if (g->clockState == gating::ClockState::Stopped) ++callsStopped;
                    if (wasState != gating::ClockState::Stopped && g->clockState == gating::ClockState::Stopped) {
                        stoppedMs = now;
                        callsStopped = 0;
                        log::Line("probe: clock held at %.3f for %llu ms over %u setup calls", lastClock,
                                  static_cast<unsigned long long>(now - changedMs), callsSinceChange);
                    } else if (wasState == gating::ClockState::Stopped && g->clockState != gating::ClockState::Stopped && stoppedMs) {
                        log::Line("probe: clock moved again to %.3f after %llu ms and %u setup calls stopped", lastClock,
                                  static_cast<unsigned long long>(now - stoppedMs), callsStopped);
                    }
                }
#endif
                std::memcpy(posedCull, cull, g->blockBytes);
                std::memcpy(posedView, view, g->blockBytes);
                posed = Pose(id, desc, posedCull, posedView, now);
                if (posed) {
                    if (!g->firstPosedMs) g->firstPosedMs = now;
                    if (now - g->firstPosedMs < kNoteViewsMs) NoteView(id);
                }
            } catch (const std::exception& e) {
                g->failed = true;
                posed = false;
                log::Line("FATAL: view: posing a view threw, so the head pose is off from here: %s", e.what());
                if (fp::Installed()) fp::Release();
                hud::Still();
                character_head::Still();
            }
        }
    }
    return posed ? g->setup(slot, viewId, context, desc, posedCull, posedView) : g->setup(slot, viewId, context, desc, cull, view);
}

constexpr char kSetupName[] = "the view setup";

}  // namespace

void WatchTimes(std::uintptr_t module, const found::QueueLoop& loop) {
    constexpr char kLoopName[] = "the loop that queues the views";
    const auto redirect = code_patch::PrepareRedirect(module + loop.call, reinterpret_cast<void*>(&QueueViews), module + loop.start, kLoopName);
    g_queueViews = reinterpret_cast<QueueViewsFn>(module + loop.start);
    code_patch::ApplyRedirect(redirect, kLoopName);
}

void Install(std::uintptr_t module, const found::Found& f, const std::optional<found::Planes>& planes, uht::view::Trackers& trackers,
             const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean) {
    if (f.blockBytes > kMaxBlockBytes || f.blockBytes % 16 != 0)
        throw std::runtime_error("a view block of " + found::Hex(f.blockBytes) + " bytes is not one the backend copies");
    g = new State();
    g->setup = reinterpret_cast<SetupFn>(module + f.setupView);
    g->blockBytes = f.blockBytes;
    g->secondTransform = f.secondTransform / sizeof(float);
    g->descFovY = f.descFovY;
    g->planes = planes;
    g->clock = reinterpret_cast<const float*>(module + f.clock);
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    g->lean = lean;
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    code_patch::ApplyRedirect(code_patch::PrepareRedirect(module + f.queueCall, reinterpret_cast<void*>(&Setup), module + f.setupView, kSetupName),
                              kSetupName);
    log::Line("view: the queue loop's call to the view setup at %p now goes through the head pose", reinterpret_cast<void*>(module + f.queueCall));
}

}  // namespace uht::frostbite::view
