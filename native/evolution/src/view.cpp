// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "discover.h"
#include "evolution_math.h"
#include "hud.h"
#include "player.h"

namespace uht::evolution::view {
namespace {

namespace log = ::cameraunlock::logging;

using UpdateFn = std::uintptr_t(__fastcall*)(std::uintptr_t camera, void* edx, float dt);
using ThisFn = std::uintptr_t(__fastcall*)(std::uintptr_t camera, void* edx);

constexpr ULONGLONG kPauseAfterMs = 250;

UpdateFn g_update = nullptr;
ThisFn g_transformed = nullptr;

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    uht::view::LeanQuery lean;
    std::mutex mu;
    // The camera the head was last put on, and whether its view still has it.
    std::uintptr_t posedCamera = 0;
    // The FOV the camera held after its update, and for which camera. In rig
    // run e9 (2026-11-24), with the sights up, it held the sights' FOV (down to
    // 31.5) after each update and 45 again after each transform handler, and
    // the frame was drawn zoomed in.
    float updateFov = 0;
    std::uintptr_t updateFovCamera = 0;
    // Since when the player camera's updates have been handed no time, 0 while
    // they are handed some, and whether that has lasted long enough to be the pause.
    ULONGLONG stoppedSince = 0;
    bool paused = false;
    bool posed = false;
    // Rebuilds per camera over the last second, for choosing the player's.
    std::map<std::uintptr_t, int> counts;
    std::uintptr_t player = 0;
    ULONGLONG countedAt = 0;
    bool loggedFirst = false;
    std::string lastHeld;
};
State* g = nullptr;

const found::Found& F() { return found::Get(); }

template <class T>
T& At(std::uintptr_t a) {
    return *reinterpret_cast<T*>(a);
}

V3 Row(std::uintptr_t a) { return {At<float>(a), At<float>(a + 4), At<float>(a + 8)}; }

void PutRow(std::uintptr_t a, V3 v) {
    At<float>(a) = static_cast<float>(v.x);
    At<float>(a + 4) = static_cast<float>(v.y);
    At<float>(a + 8) = static_cast<float>(v.z);
}

Basis CleanBasis(std::uintptr_t camera) {
    const std::int32_t world = F().core.entityWorld;
    return {Row(camera + world), Row(camera + world + 0x10), Row(camera + world + 0x20)};
}

// The camera the player sees the world through: the one rebuilt most in the
// last second. In the runs of 2026-11-12 the menus, the loading scene and play
// each rebuilt one camera at a time (a level's load hands over from the menu's
// to the level's within a second), and that camera is the one drawn.
std::uintptr_t PlayerCamera(std::uintptr_t camera) {
    ++g->counts[camera];
    const ULONGLONG now = GetTickCount64();
    if (now - g->countedAt < 1000) return g->player;
    std::uintptr_t best = 0;
    int most = 0;
    for (const auto& [c, n] : g->counts) {
        if (n > most) {
            most = n;
            best = c;
        }
    }
    if (best != g->player)
        log::Line("view: the player's camera is now %p (%d rebuilds in the last second, %zu cameras rebuilt)", reinterpret_cast<void*>(best), most,
                  g->counts.size());
    g->player = best;
    g->counts.clear();
    g->countedAt = now;
    return g->player;
}

// The pause menu stops the game's clock: the camera's update is handed no
// time while it is up (rig run d9, 2026-11-12), and the world behind it stands.
// The player's avatar hides its reticle while the game plays the opening's
// scripted part on the floor and shows it when the player gets control (rig
// run d16), and none with a camera is found in the menus or a load (run d17).
std::string HeldBy() {
    if (g->paused) return "the game is paused (its clock hands the camera no time)";
    switch (player::Now()) {
        case player::State::Absent: return "no single player avatar with a camera is found";
        case player::State::Scripted: return "the player's avatar hides its reticle";
        case player::State::Dead: return "the player is dead";
        case player::State::Playing: break;
    }
    return {};
}

std::string HeldAndNoted() {
    std::string held = HeldBy();
    if (held != g->lastHeld) {
        if (held.empty()) log::Line("view: the head pose applies");
        else log::Line("view: the head pose is held off: %s", held.c_str());
        g->lastHeld = held;
    }
    return held;
}

void WriteView(std::uintptr_t camera, const Basis& b, V3 eye) {
    const found::Core& c = F().core;
    ViewMatrix(b, eye, reinterpret_cast<float*>(camera + c.cameraView));
    PutRow(camera + c.cameraAxes, b.forward);
    PutRow(camera + c.cameraAxes + 0x10, b.up);
    PutRow(camera + c.cameraAxes + 0x20, b.right);
    reinterpret_cast<ThisFn>(F().core.viewProjection)(camera, nullptr);
}

// The camera's view rebuilt clean from its entity, by its own transform
// handler. Only ever for the camera whose update or transform is running, so
// it is alive.
void Unpose(std::uintptr_t camera) {
    if (!g->posed || g->posedCamera != camera) return;
    g->posed = false;
    g_transformed(camera, nullptr);
}

// `dt` is the update's time, null from the transform handler.
void Pose(std::uintptr_t camera, const float* dt) {
    std::lock_guard<std::mutex> lock(g->mu);
    if (PlayerCamera(camera) != camera) return;
    if (dt) {
        // Play hands the camera a lone update with no time now and then (run
        // d10, 15 s after a resume), which must not flick the view clean.
        const ULONGLONG now = GetTickCount64();
        if (*dt != 0) g->stoppedSince = 0;
        else if (!g->stoppedSince) g->stoppedSince = now;
        g->paused = g->stoppedSince && now - g->stoppedSince >= kPauseAfterMs;
    }
    // A camera that stops being the player's may already be freed (the menu's
    // goes with the level load), so it is let go untouched.
    if (g->posedCamera != camera) {
        g->posedCamera = camera;
        g->posed = false;
    }
    const Basis clean = CleanBasis(camera);
    const V3 cleanEye = Row(camera + F().core.entityPosition);
    Vec3 location = ToSharedPoint(cleanEye);
    Rot rotation = RotOf(clean);
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame, camera %p at (%.2f %.2f %.2f) m, forward (%.3f %.3f %.3f), up (%.3f %.3f %.3f), pitch %.1f yaw %.1f "
                  "roll %.1f, FOV %.2f degrees high at aspect %.3f, on thread %lu",
                  reinterpret_cast<void*>(camera), cleanEye.x, cleanEye.y, cleanEye.z, clean.forward.x, clean.forward.y, clean.forward.z,
                  clean.up.x, clean.up.y, clean.up.z, rotation.pitch, rotation.yaw, rotation.roll, At<float>(camera + F().core.cameraFov),
                  At<float>(camera + F().core.cameraAspect), GetCurrentThreadId());
    }
    if (dt) {
        g->updateFov = At<float>(camera + F().core.cameraFov);
        g->updateFovCamera = camera;
    }
    const float fovY = g->updateFovCamera == camera ? g->updateFov : At<float>(camera + F().core.cameraFov);
    g->applier->Compute(camera, location, rotation, fovY, HeldAndNoted, g->lean, [] { return player::Zoomed(); });
    pose::HeadPose head;
    if (!g->applier->Last(head)) {
        Unpose(camera);
        if (dt) hud::Place(false, 0, 0);
        return;
    }
    const Basis drawn = BasisOf(rotation);
    WriteView(camera, drawn, FromSharedPoint(location));
    g->posed = true;
    // The aim is the camera entity's, a direction at infinity: no world query
    // gives the distance, so the lean's parallax is left out.
    if (dt) {
        const double tanY = std::tan(Rad(fovY) / 2);
        const Ndc aim = Project(clean.forward, drawn, tanY * At<float>(camera + F().core.cameraAspect), tanY);
        hud::Place(true, aim.x, aim.y);
    }
}

std::uintptr_t __fastcall Update(std::uintptr_t camera, void* edx, float dt) {
    const std::uintptr_t r = g_update(camera, edx, dt);
    Pose(camera, &dt);
    return r;
}

std::uintptr_t __fastcall Transformed(std::uintptr_t camera, void* edx) {
    const std::uintptr_t r = g_transformed(camera, edx);
    Pose(camera, nullptr);
    return r;
}

template <class Fn>
void Hook(std::uintptr_t target, void* detour, Fn& original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(target, detour, &original, what);
    cameraunlock::hooks::EnableHookOrThrow(target, what);
    log::Line("view: hooked %s at %p", what, reinterpret_cast<void*>(target));
}

}  // namespace

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean) {
    g = new State();
    g->lean = lean;
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    cameraunlock::hooks::InitializeHooksOrThrow();
    Hook(F().core.update, reinterpret_cast<void*>(&Update), g_update, "the camera's update");
    Hook(F().core.transformed, reinterpret_cast<void*>(&Transformed), g_transformed, "the camera's transform handler");
}

}  // namespace uht::evolution::view
