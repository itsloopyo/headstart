// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "lean.h"
#include "player.h"

namespace uht::cdc::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using UpdateFn = std::uintptr_t(__fastcall*)(void* self, void* edx);
using AccessorFn = float*(__fastcall*)(void* self, void* edx);
using IsInStateFn = char(__fastcall*)(void* self, void* edx, int state);

// How far past the near plane the lean's standoff must sit, so an angled wall
// or the trim in front of its collision is not cut either
// (src/camera_hook.cpp:513 in deus-ex-human-revolution-headtracking).
constexpr double kNearPlaneMargin = 1.5;
// What a near plane global may read, world units (40 in both builds).
constexpr float kNearMin = 1.0f, kNearMax = 1000.0f;
// What the aspect global may read before it is taken as the frame's.
constexpr float kAspectMin = 0.1f, kAspectMax = 10.0f;

struct State {
    Setup setup;
    std::unique_ptr<uht::view::PoseApplier> applier;
    UpdateFn update = nullptr;
    AccessorFn accessor = nullptr;
    std::vector<std::uintptr_t> renderReads;  // sorted
    // The camera that holds this frame's pose, and the transform the game built
    // for it, handed to every game-thread read that is not the drawn view's.
    // The engine reads it with aligned moves.
    alignas(16) float clean[16] = {};
    void* posedCamera = nullptr;
    std::atomic<bool> haveClean{false};
    std::atomic<DWORD> gameThread{0};
    Frame frame;
    bool loggedDecoupled = false;
    std::string lastSaid;
    double lastRadius = 0, loggedRadius = 0;
};

State* g = nullptr;

void Say(std::string_view why) {
    if (g->lastSaid == why) return;
    g->lastSaid = why;
    log::Line("view: %s", g->lastSaid.c_str());
}

std::uintptr_t VtableOf(const void* object) { return *static_cast<const std::uintptr_t*>(object); }

bool IsRenderRead(std::uintptr_t ret) { return std::binary_search(g->renderReads.begin(), g->renderReads.end(), ret); }

// The player camera's world slot. The pose is in the transform from the
// update to the next one; the drawn view's reads and the render thread get it
// as it stands, every other game-thread read the clean one.
float* __fastcall Accessor(void* self, void* edx) {
    float* live = g->accessor(self, edx);
    if (GetCurrentThreadId() != g->gameThread.load(std::memory_order_relaxed)) return live;
    if (self != g->posedCamera || !g->haveClean.load(std::memory_order_acquire)) return live;
    if (IsRenderRead(reinterpret_cast<std::uintptr_t>(_ReturnAddress()))) return live;
    if (!g->loggedDecoupled) {
        g->loggedDecoupled = true;
        log::Line("view: decoupled: the drawn view's reads get the posed camera, aim and gameplay the clean one");
    }
    return g->clean;
}

bool Sane(float v, float lo, float hi) { return std::isfinite(v) && v > lo && v < hi; }

std::optional<double> Aspect() {
    if (!g->setup.frame) return std::nullopt;
    const float a = *reinterpret_cast<const float*>(g->setup.frame->aspect);
    if (!Sane(a, kAspectMin, kAspectMax)) return std::nullopt;
    return a;
}

// The player controller, through the pawn of the player's instance, or null.
// Read guarded: the pawn's member is the code's say, not the type's.
void* Controller() {
    using PawnOfFn = void*(__cdecl*)(void* instance);
    const auto& s = g->setup.sights;
    if (!s || !g->setup.player) return nullptr;
    void* entity = Entity(*g->setup.player);
    if (!entity) return nullptr;
    const void* pawn = reinterpret_cast<PawnOfFn>(s->pawnOf)(entity);
    if (!pawn) return nullptr;
    void* controller = nullptr;
    std::uintptr_t vtable = 0;
    if (!cameraunlock::memory::SafeCopy(&controller, reinterpret_cast<std::uintptr_t>(pawn) + s->controller, sizeof controller) || !controller) return nullptr;
    if (!cameraunlock::memory::SafeCopy(&vtable, reinterpret_cast<std::uintptr_t>(controller), sizeof vtable) || vtable != s->controllerVtable) return nullptr;
    return controller;
}

bool Aiming() {
    void* controller = Controller();
    return controller && reinterpret_cast<IsInStateFn>(g->setup.sights->isInState)(controller, nullptr, static_cast<int>(g->setup.sights->state)) != 0;
}

// The lean's standoff: the profile's, or what keeps the whole near plane out of
// a wall the head turns to, whichever is further (src/camera_hook.cpp:527-540 in deus-ex-human-revolution-headtracking).
void KeepNearPlaneOut(double tanHalfV, double aspect) {
    if (!g->setup.lean.query || !g->setup.frame) return;
    const float nearUnits = *reinterpret_cast<const float*>(g->setup.frame->nearPlane);
    double radius = g->setup.collisionRadiusCm;
    if (Sane(nearUnits, kNearMin, kNearMax)) {
        const double nearCm = nearUnits * kCmPerMetre / g->setup.unitsPerMetre;
        const double tanH = tanHalfV * aspect;
        radius = std::max({radius, nearCm * kNearPlaneMargin, nearCm * std::sqrt(1 + tanHalfV * tanHalfV + tanH * tanH)});
    }
    if (radius == g->lastRadius) return;
    g->lastRadius = radius;
    lean::SetRadius(radius);
    // The sights narrow the FOV over a few frames: logged once it has moved a centimetre.
    if (std::fabs(radius - g->loggedRadius) < 1.0) return;
    g->loggedRadius = radius;
    log::Line("lean: the eye is kept %.1f cm off walls (the profile asks %.1f; the near plane is %.1f units)", radius, g->setup.collisionRadiusCm,
              nearUnits);
}

void StandDown() {
    g->haveClean.store(false, std::memory_order_release);
    g->frame.posed = false;
}

void Pose(void* manager) {
    const auto m = static_cast<std::uint8_t*>(manager);
    void* camera = *reinterpret_cast<void**>(m + g->setup.camera.active);
    if (!camera) return StandDown();
    float* world = reinterpret_cast<float*>(static_cast<std::uint8_t*>(camera) + g->setup.camera.worldMember);
    const bool player = VtableOf(camera) == g->setup.camera.playerCamera;
    const std::optional<Transform> clean = ReadTransform(world);
    if (!clean) {
        Say("the camera's world transform has no orthogonal basis; the pose is held off");
        return StandDown();
    }
    const double tanHalfV = *reinterpret_cast<const float*>(m + g->setup.camera.tanHalfFov);
    const std::optional<double> aspect = Aspect();
    const double hfov = aspect && tanHalfV > 0 ? HorizontalFovDeg(tanHalfV, *aspect) : 0.0;
    if (aspect) KeepNearPlaneOut(tanHalfV, *aspect);
    lean::SetEyeW(world[15]);
    Vec3 eye{};
    Rot rot{};
    ToShared(*clean, g->setup.unitsPerMetre, eye, rot);
    const bool aiming = Aiming();
    g->applier->Compute(
        reinterpret_cast<std::uintptr_t>(camera), eye, rot, hfov,
        [player]() -> std::string {
            if (!player) return "the game's camera is not the player's own (a cutscene or a scripted camera)";
            return {};
        },
        g->setup.lean, g->setup.sights ? std::function<bool()>([aiming] { return aiming; }) : std::function<bool()>());
    pose::HeadPose head;
    if (!player || !g->applier->Last(head)) return StandDown();
    const Transform drawn = FromShared(*clean, g->setup.unitsPerMetre, eye, rot);
    std::memcpy(g->clean, world, sizeof g->clean);
    WriteTransform(drawn, world);
    g->posedCamera = camera;
    g->haveClean.store(true, std::memory_order_release);
    g->frame = {true, *clean, drawn, tanHalfV, aspect.value_or(0.0), g->applier->MarkerOpacity()};
}

#ifdef UHT_DEV_INPUT
// What the camera and the player are doing, logged when it changes: the
// camera's class, the player states that are on, and how often the update runs.
std::string ClassOf(const void* object) {
    const std::uintptr_t vt = VtableOf(object);
    const std::uintptr_t col = *reinterpret_cast<const std::uintptr_t*>(vt - 4);
    const std::uintptr_t type = *reinterpret_cast<const std::uintptr_t*>(col + 12);
    return reinterpret_cast<const char*>(type + 8);
}

void Probe(void* manager) {
    static std::string lastClass, lastStates;
    static unsigned long long lastMs = 0, windowMs = 0;
    static unsigned calls = 0;
    const unsigned long long now = GetTickCount64();
    if (!windowMs) windowMs = now;
    ++calls;
    if (now - windowMs >= 2000) {
        log::Line("probe: the camera manager updated %u times in %llu ms", calls, now - windowMs);
        windowMs = now;
        calls = 0;
    }
    void* camera = *reinterpret_cast<void**>(static_cast<std::uint8_t*>(manager) + g->setup.camera.active);
    const std::string cls = camera ? ClassOf(camera) : "none";
    if (cls != lastClass) {
        lastClass = cls;
        log::Line("probe: active camera %s", cls.c_str());
    }
    if (now - lastMs < 500 || !g->setup.sights || !g->setup.player) return;
    lastMs = now;
    void* controller = Controller();
    if (!controller) return;
    std::string states;
    for (int id = 0; id < 0x200; ++id)
        if (reinterpret_cast<IsInStateFn>(g->setup.sights->isInState)(controller, nullptr, id)) states += std::to_string(id) + " ";
    if (states != lastStates) {
        lastStates = states;
        log::Line("probe: player states on: %s", states.c_str());
    }
}
#endif

std::uintptr_t __fastcall Update(void* self, void* edx) {
    g->gameThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    // The game rebuilds the world transform from the player's look in here, so
    // the pose always goes onto a clean one and never compounds.
    g->haveClean.store(false, std::memory_order_release);
    const std::uintptr_t result = g->update(self, edx);
#ifdef UHT_DEV_INPUT
    Probe(self);
#endif
    Pose(self);
    return result;
}

// The player camera's world slot, served by Accessor. Written before the
// update is hooked, so no frame is posed without it.
void PatchAccessor() {
    auto** slot = reinterpret_cast<void**>(g->setup.camera.playerCamera + g->setup.camera.worldSlot);
    // Read before the slot leads to Accessor, which calls on through it.
    g->accessor = reinterpret_cast<AccessorFn>(*slot);
    hooks::SwapSlot(slot, reinterpret_cast<void*>(&Accessor), "the player camera's world accessor");
}

}  // namespace

const Frame* Current() {
    if (!g || GetCurrentThreadId() != g->gameThread.load(std::memory_order_relaxed)) return nullptr;
    return &g->frame;
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->renderReads.assign(setup.camera.renderReads.begin(), setup.camera.renderReads.end());
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    PatchAccessor();
    hooks::InstallHookOrThrow(setup.camera.update, reinterpret_cast<void*>(&Update), reinterpret_cast<void**>(&g->update), "the camera manager's update");
    log::Line("view: the camera manager's update (%p) hooked; the player camera's world slot +0x%X (field +0x%X) served by the backend, "
              "%zu reads of it draw the view",
              reinterpret_cast<void*>(setup.camera.update), setup.camera.worldSlot, setup.camera.worldMember, g->renderReads.size());
}

}  // namespace uht::cdc::view
