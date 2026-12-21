// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_hold.h"
#include "cache_gate.h"
#include "cathode_math.h"
#include "client_aspect.h"
#include "hud.h"
#include "lean.h"
#include "live_light.h"
#ifdef UHT_DEV_INPUT
#include "view_dev.h"
#endif

namespace uht::cathode::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using PublishFn = std::uintptr_t(__fastcall*)(void* self, void* edx);
using DeriveFn = std::uintptr_t(__fastcall*)(void* camera, void* edx);
using TaskFn = int(__cdecl*)();

// How far apart, per component, a derived forward may be from the drawn
// camera's and still be its own.
constexpr double kSameForward = 1e-3;
#ifdef UHT_DEV_INPUT
constexpr unsigned long long kReticleLogMs = 1000;
#else
constexpr unsigned long long kReticleLogMs = 60000;
#endif
// Publishes a change in whether the follow modifier reads must hold before it is logged.
constexpr int kModifierSettle = 30;

std::uintptr_t U32(std::uintptr_t at) { return *reinterpret_cast<const std::uint32_t*>(at); }
bool Flag(std::uintptr_t at) { return *reinterpret_cast<const char*>(at) != 0; }
float* Floats(std::uintptr_t at) { return reinterpret_cast<float*>(at); }

Camera ReadCamera(std::uintptr_t entity, const found::Publish& p) {
    const float* q = Floats(entity + p.orientation);
    const float* e = Floats(entity + p.position);
    return {{e[0], e[1], e[2]}, {q[0], q[1], q[2], q[3]}};
}

// A camera's turn and eye as the floats written on the entity.
struct Written {
    float q[4];
    float e[3];
};

Written Store(const Camera& c) {
    return {{static_cast<float>(c.orientation.x), static_cast<float>(c.orientation.y), static_cast<float>(c.orientation.z),
             static_cast<float>(c.orientation.w)},
            {static_cast<float>(c.eye.x), static_cast<float>(c.eye.y), static_cast<float>(c.eye.z)}};
}

void Put(std::uintptr_t entity, const found::Publish& p, const Written& w) {
    std::memcpy(Floats(entity + p.orientation), w.q, sizeof w.q);
    std::memcpy(Floats(entity + p.position), w.e, sizeof w.e);
}

bool HoldsTurn(std::uintptr_t entity, const found::Publish& p, const Written& w) {
    return std::memcmp(Floats(entity + p.orientation), w.q, sizeof w.q) == 0;
}
bool HoldsEye(std::uintptr_t entity, const found::Publish& p, const Written& w) {
    return std::memcmp(Floats(entity + p.position), w.e, sizeof w.e) == 0;
}
bool Holds(std::uintptr_t entity, const found::Publish& p, const Written& w) { return HoldsTurn(entity, p, w) && HoldsEye(entity, p, w); }

// Puts `back` over each of the entity's turn and eye that still holds what
// `was` wrote. The game may have moved one of them since (a step moves only
// the eye), and that stands; the other is still ours to take back.
void TakeBack(std::uintptr_t entity, const found::Publish& p, const Written& was, const Written& back) {
    if (HoldsTurn(entity, p, was)) std::memcpy(Floats(entity + p.orientation), back.q, sizeof back.q);
    if (HoldsEye(entity, p, was)) std::memcpy(Floats(entity + p.position), back.e, sizeof back.e);
}

// The render camera's cached eye and forward, each four floats.
using Cache = float[2][4];

enum class Role {
    // A gameplay task: runs with the clean camera's cache on.
    kAimsClean,
    // A render job that reads the cached eye and forward: runs with the drawn one.
    kDrawsWithCache,
    // The gameplay task that places what hangs off the camera: runs with the head on the entity.
    kCarriesHead,
};

struct Task {
    const char* name = nullptr;
    TaskFn original = nullptr;
    Role role = Role::kAimsClean;
    bool seen = false;
};

constexpr std::size_t kMaxTasks = 16;

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    PublishFn publish = nullptr;
    DeriveFn derive = nullptr;
    Task tasks[kMaxTasks];

    // This frame's pose, from the publish to the next one. The publish writes
    // it and ENTITY_MANAGER, on a worker thread, reads it and turns the entity
    // for the torch: every write to the entity and to these is under poseLock.
    SRWLOCK poseLock = SRWLOCK_INIT;
    bool inPublish = false;
    DWORD publishThread = 0;
    bool posed = false;
    // Whether this frame's camera modifier is one of the profile's aiming values.
    bool aiming = false;
    std::uintptr_t entity = 0;
    Written clean{}, drawn{};
    // What ENTITY_MANAGER runs with: the drawn eye, turned by the light
    // multiplier times the head's turn.
    Written lit{};
    Camera cleanCamera, drawnCamera;
    // The render camera the publish derived the cached eye and forward on,
    // and the two as the engine derived them (drawn) and as the clean camera
    // has them.
    std::uintptr_t renderCamera = 0;
    Cache drawnCache{}, cleanCache{};
    // Gameplay tasks run with the clean cache on, render jobs with the drawn
    // one, never at once: the first gameplay task in puts the clean one on,
    // the last one out puts the drawn one back. renderCamera and both caches
    // are read and written inside it.
    CacheGate cacheGate;

    // The camera choice last logged: the entity, then the manager's fields LogCamera prints.
    std::uintptr_t lastCamera[6] = {};
    std::string lastSaid;
    unsigned long long reticleLoggedAt = 0;
    // Why the crosshair cannot be placed on the drawn view, empty while it can.
    std::string reticleHeldFor;
};

State* g = nullptr;

const found::Publish& P() { return g->setup.publish; }

class PoseLock {
public:
    PoseLock() { AcquireSRWLockExclusive(&g->poseLock); }
    ~PoseLock() { ReleaseSRWLockExclusive(&g->poseLock); }
    PoseLock(const PoseLock&) = delete;
    PoseLock& operator=(const PoseLock&) = delete;
};

// The frame's width over height. The game renders at its resolution and
// stretches that into the window's client, so the client is the frame's shape
// only until the window is resized by hand; the HUD's buffer is the frame's
// size, and is read whenever the crosshair is on. Without the HUD, the client.
std::optional<double> Aspect() {
    if (g->setup.hud) return hud::BufferAspect();
    return ClientAspect();
}

// The publish's drawn field of view, degrees, as it stored it last. The
// projection it builds is a vertical field of view across the window's
// aspect (measured against the camera's projection; see the profile).
double FovDeg() { return *Floats(P().fov); }

std::optional<TanHalves> FrameHalves() {
    const auto aspect = Aspect();
    return TanHalvesOf(FovDeg(), aspect);
}

// The camera entity the publish will draw from, chosen the way it chooses:
// the primary when enabled and not suppressed, the secondary over it while
// that is live.
std::uintptr_t Chosen(std::uintptr_t manager) {
    std::uintptr_t chosen = 0;
    const std::uintptr_t primary = U32(manager + P().primary);
    if (primary && Flag(primary + P().primaryEnabled) && !Flag(primary + P().primarySuppressed)) chosen = primary;
    const std::uintptr_t secondary = U32(manager + P().secondary);
    if (Flag(manager + P().secondaryLive) && secondary) chosen = secondary;
    return chosen;
}

bool PlayersCamera(std::uintptr_t manager, std::uintptr_t entity) {
    return entity && (entity == U32(manager + P().playerCameras[0]) || entity == U32(manager + P().playerCameras[1]));
}

void LogCamera(std::uintptr_t manager, std::uintptr_t entity) {
    const std::uintptr_t now[6] = {entity, U32(manager + P().primary), U32(manager + P().secondary), Flag(manager + P().secondaryLive),
                                   U32(manager + P().playerCameras[0]), U32(manager + P().playerCameras[1])};
    if (std::equal(std::begin(now), std::end(now), std::begin(g->lastCamera))) return;
    std::copy(std::begin(now), std::end(now), std::begin(g->lastCamera));
    log::Line("view: camera %p (primary %p, secondary %p%s; the player's %p and %p)", reinterpret_cast<void*>(now[0]), reinterpret_cast<void*>(now[1]),
              reinterpret_cast<void*>(now[2]), now[3] ? " live" : "", reinterpret_cast<void*>(now[4]), reinterpret_cast<void*>(now[5]));
}

// A reason the pose or the cache was left alone, logged when it is new.
void Say(const char* why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", why);
}

// The modifier asked of the player camera's follow behavior, which the game's
// own lookup finds, or nothing when the camera has none or it does not read.
// Whether it reads is logged once a change has held for kModifierSettle publishes,
// so a camera hand-over that flips it frame to frame does not fill the log.
std::optional<std::uint32_t> Modifier(std::uintptr_t manager) {
    if (!g->setup.modifier) return std::nullopt;
    const std::uintptr_t camera = U32(manager + P().playerCameras[0]);
    if (!camera) return std::nullopt;
    const found::Modifier& at = g->setup.modifierAt;
    static const char* said = nullptr;
    static const char* seen = nullptr;
    static int held = 0;
    const auto tell = [](const char* now) {
        held = now == seen ? held + 1 : 1;
        seen = now;
        if (said == now || held < kModifierSettle) return;
        said = now;
        log::Line("view: %s", now);
    };
    // The manager may still hold a camera it is tearing down. One whose memory is gone, or has gone to something
    // that is not one of the game's objects, is not handed to the game's lookup: its first word must read, and be a
    // vtable in the image's read-only data.
    std::uint32_t vtable = 0;
    if (!cameraunlock::memory::SafeCopy(&vtable, camera, sizeof vtable) || !g->setup.rdata.Holds(vtable)) {
        tell("the player camera does not read as one of the game's objects, so the follow modifier is not read");
        return std::nullopt;
    }
    using FindFn = std::uintptr_t(__fastcall*)(std::uintptr_t self, void* edx, std::uintptr_t type, std::uintptr_t name);
    const std::uintptr_t behavior = reinterpret_cast<FindFn>(at.find)(camera, nullptr, at.type, at.name);
    if (!behavior) {
        tell("the player camera has no follow behavior, so the follow modifier is not read");
        return std::nullopt;
    }
    std::uint32_t v = 0;
    if (!cameraunlock::memory::SafeCopy(&v, behavior + at.requested, sizeof v)) {
        tell("the player camera's follow behavior does not read, so the follow modifier is not read");
        return std::nullopt;
    }
    tell("the player camera's follow modifier reads");
    return v;
}

bool Among(std::optional<std::uint32_t> v, const std::vector<std::uint32_t>& set) {
    return v && std::find(set.begin(), set.end(), *v) != set.end();
}

// Why the pose is held off this frame, or "". `modifier` is Modifier(manager).
std::string HeldBy(std::uintptr_t manager, std::uintptr_t entity, std::optional<std::uint32_t> modifier) {
    const found::Pause& pause = g->setup.pause;
    const std::uintptr_t holder = U32(pause.holder);
    if (!holder) return "the game has no pause state yet (loading)";
    if (U32(holder + pause.field) & pause.mask) return "the game is paused (a menu, a load or a screen over the game)";
    if (!PlayersCamera(manager, entity)) return "the game's camera is not the player's own (a cutscene or a scripted camera)";
    if (g->setup.modifier && Among(modifier, g->setup.modifier->gate))
        return "the player's camera is in follow modifier " + std::to_string(*modifier) + ", which the profile holds the pose off for (the motion tracker up)";
    return {};
}

// Takes the head off the entity where it still holds what was written (the
// publish's pose, or the torch's from an ENTITY_MANAGER still running): the
// game may have moved it since (the mouse, a step), and that stands. Under
// poseLock.
void Unpose() {
    if (!g->posed) return;
    TakeBack(g->entity, P(), g->drawn, g->clean);
    TakeBack(g->entity, P(), g->lit, g->clean);
}

void PutCache(const Cache& cache) {
    if (!g->renderCamera) return;
    std::memcpy(Floats(g->renderCamera + P().derivedEye), cache[0], sizeof cache[0]);
    std::memcpy(Floats(g->renderCamera + P().derivedForward), cache[1], sizeof cache[1]);
}

void LogReticle(const lean::Ray& ray, const std::optional<Ndc>& ndc, const TanHalves& halves, const V3& eye, const V3& end) {
    const unsigned long long now = GetTickCount64();
    if (now - g->reticleLoggedAt < kReticleLogMs) return;
    g->reticleLoggedAt = now;
    char b[200];
    std::snprintf(b, sizeof b, "reticle: aim at %s, %s, fov %.2f deg (vertical) at aspect %.3f", ray.distance ? (std::to_string(*ray.distance) + " m").c_str() : "nothing hit",
                  ndc ? (std::to_string(ndc->x) + ", " + std::to_string(ndc->y) + " ndc").c_str() : "behind the view", FovDeg(),
                  halves.x / halves.y);
    log::Line("%s", b);
#ifdef UHT_DEV_INPUT
    dev::ProbeLayers(*g->setup.raycast, eye, end);
#else
    (void)eye;
    (void)end;
#endif
}

// Moves the crosshair's overlays onto where the clean aim lands in the drawn
// view, or puts them back when that is not known this frame.
void Reticle() {
    if (!g->setup.hud) return;
    const bool world = lean::WorldUp(*g->setup.raycast);
    const std::string heldFor = !world ? "the game has no world to trace the shot in"
                                : !FrameHalves()                   ? "the drawn view's FOV or aspect does not read"
                                                                   : "";
    if (!world) {
        // The main menu has no world and no shot to trace.
        if (g->posed) {
            g->reticleHeldFor = heldFor;
            uht::hold::Waiting("crosshair", heldFor);
        }
    } else if (heldFor != g->reticleHeldFor) {
        g->reticleHeldFor = heldFor;
        if (heldFor.empty()) uht::hold::Ready("crosshair");
        else uht::hold::Missing("crosshair", heldFor);
    }
    if (!g->posed || !g->setup.aimLayer) {
        hud::Update(std::nullopt, false);
        return;
    }
    const auto halves = FrameHalves();
    if (!halves) {
        hud::Update(std::nullopt, false);
        return;
    }
    const Camera& clean = g->cleanCamera;
    const V3 end = Add(clean.eye, Scale(clean.Forward(), g->setup.aimMetres));
    const lean::Ray ray = lean::Cast(*g->setup.raycast, clean.eye, end, *g->setup.aimLayer);
    if (!ray.queried) {
        // No world to trace: nothing says where the shot lands this frame.
        hud::Update(std::nullopt, false);
        return;
    }
    const auto ndc = Project(g->drawnCamera, AimPoint(clean, ray.distance), halves->x, halves->y);
    hud::Update(ndc, g->aiming);
    LogReticle(ray, ndc, *halves, clean.eye, end);
}

// Takes last frame's head off the entity and the render camera's cache out of
// reach, before this frame's camera is chosen.
void ForgetLastFrame() {
    {
        PoseLock lock;
        Unpose();
        g->posed = false;
    }
    g->aiming = false;
    // A gameplay task still in would leave the clean cache on for the render
    // jobs once renderCamera is gone, so the drawn one goes back first.
    g->cacheGate.Locked([](bool gameplayIn) {
        if (gameplayIn) PutCache(g->drawnCache);
        g->renderCamera = 0;
    });
}

// Computes this frame's head pose on the chosen camera entity and puts it on
// the entity for the publish, unless something holds it off.
void PoseCamera(std::uintptr_t manager, std::uintptr_t entity) {
    const Camera clean = ReadCamera(entity, P());
    if (!IsUnit(clean.orientation)) {
        Say("the camera entity's orientation is not a unit quaternion: the pose is held off");
        return;
    }
    Vec3 eye{};
    Rot rot{};
    ToShared(clean, eye, rot);
    const std::optional<std::uint32_t> modifier = Modifier(manager);
    g->aiming = g->setup.modifier && Among(modifier, g->setup.modifier->aiming);
    std::function<bool()> aiming;
    if (g->setup.modifier && !g->setup.modifier->aiming.empty()) aiming = [] { return g->aiming; };
    g->applier->Compute(entity, eye, rot, HorizontalFovDeg(FrameHalves()), [&] { return HeldBy(manager, entity, modifier); }, g->setup.lean,
                        aiming);
    pose::HeadPose head;
    if (!g->applier->Last(head)) return;
    Camera drawn = FromShared(eye, rot);
    drawn.orientation = SameHemisphere(drawn.orientation, clean.orientation);
    PoseLock lock;
    g->entity = entity;
    g->cleanCamera = clean;
    g->drawnCamera = drawn;
    g->clean = Store(clean);
    g->drawn = Store(drawn);
    g->lit = Store({drawn.eye, ScaledTurn(clean.orientation, drawn.orientation, ::uht::view::LightMultiplier())});
    Put(entity, P(), g->drawn);
    g->posed = true;
}

std::uintptr_t __fastcall Publish(void* self, void* edx) {
    const auto manager = reinterpret_cast<std::uintptr_t>(self);
    ForgetLastFrame();
    if (const std::uintptr_t entity = Chosen(manager)) {
        LogCamera(manager, entity);
#ifdef UHT_DEV_INPUT
        dev::Watch(manager, entity, FovDeg());
        dev::LogIfAsked(manager);
#endif
        PoseCamera(manager, entity);
    }
    g->publishThread = GetCurrentThreadId();
    g->inPublish = true;
    const std::uintptr_t r = g->publish(self, edx);
    g->inPublish = false;
    Reticle();
    PoseLock lock;
    Unpose();
    return r;
}

bool IsDrawnForward(const float* derived) {
    const V3 want = g->drawnCamera.Forward();
    return !(std::fabs(derived[0] - want.x) > kSameForward || std::fabs(derived[1] - want.y) > kSameForward ||
             std::fabs(derived[2] - want.z) > kSameForward);
}

void CacheOf(float (&out)[4], const V3& v, float w) {
    out[0] = static_cast<float>(v.x);
    out[1] = static_cast<float>(v.y);
    out[2] = static_cast<float>(v.z);
    out[3] = w;
}

std::uintptr_t __fastcall Derive(void* camera, void* edx) {
    const std::uintptr_t r = g->derive(camera, edx);
    if (!g->inPublish || !g->posed || GetCurrentThreadId() != g->publishThread) return r;
    // Other points of view (shadows, reflections) may be derived in the
    // publish too: the player's is the one whose forward is the drawn camera's.
    if (!IsDrawnForward(Floats(reinterpret_cast<std::uintptr_t>(camera) + P().derivedForward))) {
        Say("a derive in the publish was not the drawn camera's, and was left alone");
        return r;
    }
    g->cacheGate.Locked([camera](bool gameplayIn) {
        g->renderCamera = reinterpret_cast<std::uintptr_t>(camera);
        std::memcpy(g->drawnCache[0], Floats(g->renderCamera + P().derivedEye), sizeof g->drawnCache[0]);
        std::memcpy(g->drawnCache[1], Floats(g->renderCamera + P().derivedForward), sizeof g->drawnCache[1]);
        CacheOf(g->cleanCache[0], g->cleanCamera.eye, g->drawnCache[0][3]);
        CacheOf(g->cleanCache[1], g->cleanCamera.Forward(), g->drawnCache[1][3]);
        // A task still running from the last frame keeps the clean one.
        if (gameplayIn) PutCache(g->cleanCache);
    });
    return r;
}

// The torch, the helmet and anything else placed off the camera entity
// follow the head, all leading it by the light multiplier: the torch has no
// task of its own to lead in alone (the space suit's helmet turns 1.5x too;
// an owner check).
int RunWithHead(const Task& t) {
    std::uintptr_t entity = 0;
    Written lit{}, clean{};
    bool put = false;
    {
        PoseLock lock;
        put = g->posed && Holds(g->entity, P(), g->clean);
        entity = g->entity;
        lit = g->lit;
        clean = g->clean;
        if (put) Put(entity, P(), lit);
    }
    const int r = t.original();
    if (put) {
        PoseLock lock;
        TakeBack(entity, P(), lit, clean);
    }
    return r;
}

// The render jobs light and cull the drawn view from the cache and run on
// other threads while gameplay tasks hold the clean one in it.
int RunDrawing(const Task& t) {
    g->cacheGate.Enter(CacheGate::kRender, [] {});
    const int r = t.original();
    g->cacheGate.Leave([] {});
    return r;
}

int RunAiming(const Task& t) {
    g->cacheGate.Enter(CacheGate::kGameplay, [] { PutCache(g->cleanCache); });
    const int r = t.original();
    g->cacheGate.Leave([] { PutCache(g->drawnCache); });
    return r;
}

const char* RoleSaid(Role r) {
    switch (r) {
        case Role::kCarriesHead: return ", with the head on the camera";
        case Role::kDrawsWithCache: return ", drawing with the drawn camera";
        case Role::kAimsClean: break;
    }
    return ", aiming with the clean camera";
}

int RunTask(int index) {
    Task& t = g->tasks[index];
    if (!t.seen) {
        t.seen = true;
        log::Line("view: %s runs (thread %lu)%s", t.name, GetCurrentThreadId(), RoleSaid(t.role));
    }
    switch (t.role) {
        case Role::kCarriesHead: return RunWithHead(t);
        case Role::kDrawsWithCache: return RunDrawing(t);
        case Role::kAimsClean: break;
    }
    return RunAiming(t);
}

template <int I>
int __cdecl TaskDetour() {
    return RunTask(I);
}

constexpr TaskFn kDetours[] = {&TaskDetour<0>,  &TaskDetour<1>,  &TaskDetour<2>,  &TaskDetour<3>,  &TaskDetour<4>,  &TaskDetour<5>,
                               &TaskDetour<6>,  &TaskDetour<7>,  &TaskDetour<8>,  &TaskDetour<9>,  &TaskDetour<10>, &TaskDetour<11>,
                               &TaskDetour<12>, &TaskDetour<13>, &TaskDetour<14>, &TaskDetour<15>};
static_assert(std::size(kDetours) == kMaxTasks);

Role RoleOf(std::size_t index, const char* name) {
    if (index >= found::kGameplayTaskCount) return Role::kDrawsWithCache;
    return std::strcmp(name, found::kCarriesHeadTask) == 0 ? Role::kCarriesHead : Role::kAimsClean;
}

void CreateHooks(const found::Tasks& tasks, std::size_t taskCount) {
    hooks::CreateHookOrThrow(P().function, reinterpret_cast<void*>(&Publish), &g->publish, "the camera publish");
    hooks::CreateHookOrThrow(P().derive, reinterpret_cast<void*>(&Derive), &g->derive, "the cached forward's derive");
    for (std::size_t i = 0; i < taskCount; ++i) {
        Task& t = g->tasks[i];
        const bool render = i >= found::kGameplayTaskCount;
        t.name = render ? found::kRenderTasks[i - found::kGameplayTaskCount] : found::kGameplayTasks[i];
        t.role = RoleOf(i, t.name);
        hooks::CreateHookOrThrow(tasks.byName.at(t.name), reinterpret_cast<void*>(kDetours[i]), &t.original, t.name);
    }
}

// The publish (which poses the camera) on last: no frame is drawn with the
// head on and the aim on it.
void EnableHooks(const found::Tasks& tasks, std::size_t taskCount) {
    for (std::size_t i = 0; i < taskCount; ++i) hooks::EnableHookOrThrow(tasks.byName.at(g->tasks[i].name), g->tasks[i].name);
    hooks::EnableHookOrThrow(P().derive, "the cached forward's derive");
    hooks::EnableHookOrThrow(P().function, "the camera publish");
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    hooks::InitializeHooksOrThrow();
    const std::size_t taskCount = found::kGameplayTaskCount + found::kRenderTaskCount;
    if (taskCount > kMaxTasks) throw std::logic_error("more frame tasks than task detours");
    // Every detour made before any is on.
    CreateHooks(setup.tasks, taskCount);
    EnableHooks(setup.tasks, taskCount);
    log::Line("view: the camera publish (%p), the derive (%p), %zu gameplay tasks and %zu render jobs hooked", reinterpret_cast<void*>(P().function),
              reinterpret_cast<void*>(P().derive), found::kGameplayTaskCount, found::kRenderTaskCount);
}

}  // namespace uht::cathode::view
