// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_aim.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "aim_projection.h"
#include "creation_detour.h"
#include "creation_view.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::creation::aim {
namespace {

namespace log = cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

using PickFn = void (*)(void*, void*, float*, float*);
PickFn g_pick = nullptr;
bool g_loggedPick = false;

// The game casts the pick along the NiCamera's forward, which carries the
// head pose; it is cast along the clean aim instead, from where the eye is.
// skyrim-special-edition-headtracking src/hooks/crosshair_override.cpp
void PickDetour(void* self, void* world, float* origin, float* direction) {
    const view::Shot s = view::LastShot();
    if (!s.valid || !direction) {
        g_pick(self, world, origin, direction);
        return;
    }
    double aim[3];
    RayThrough(s.clean, s.orientation, s.right, s.top, 0, 0, aim);
    const double len = std::sqrt(aim[0] * aim[0] + aim[1] * aim[1] + aim[2] * aim[2]);
    const float saved[3] = {direction[0], direction[1], direction[2]};
    for (int k = 0; k < 3; ++k) direction[k] = static_cast<float>(aim[k] / len);
    if (!g_loggedPick) {
        g_loggedPick = true;
        log::Line("aim: crosshair pick cast along the clean aim (%.3f %.3f %.3f) in place of (%.3f %.3f %.3f)", direction[0],
                  direction[1], direction[2], saved[0], saved[1], saved[2]);
    }
    g_pick(self, world, origin, direction);
    for (int k = 0; k < 3; ++k) direction[k] = saved[k];
}

// Fallout 4 builds a shot from the NiCamera's forward, and converges it onto
// the point the auto-aim solver cached that frame from the same camera. With
// the camera alone made clean a 35 degree head turn still swung the shot 46.5
// degrees; with the solve repeated from the clean camera, 2.6
// (fallout-4-headtracking src/hooks/aim_decoupling.cpp).
using LaunchFn = std::uintptr_t (*)(void*);
using AutoAimFn = void* (*)(void*, float, char);
using BoundFn = std::uintptr_t (*)(void*, const float*, float*, float*, float);

code::Fire g_fireCfg;
std::uintptr_t g_playerVtable = 0;
LaunchFn g_launch = nullptr;
AutoAimFn g_autoAim = nullptr;
BoundFn g_bound = nullptr;
std::atomic<float> g_aimDistance{0};
std::atomic<char> g_aimSighted{0};
std::atomic<bool> g_aimSeen{false};
thread_local bool t_solvingForPlayer = false;
std::atomic<ULONGLONG> g_shotLoggedAt{0};

bool IsPlayer(void* actor) { return actor && g_mem.Ptr(reinterpret_cast<std::uintptr_t>(actor)) == g_playerVtable; }

void* AutoAimDetour(void* actor, float distance, char sighted);

std::uintptr_t LaunchClean(void* launch, void* shooter) {
    view::CleanSwap s;
    view::BeginClean(s);
    __try {
        // As the frame's own solve runs, so BoundDetour hands the projection the
        // clean camera here too: the swap leaves the NiCamera's worldToCam on
        // the drawn view. It stays inside the swap, since the solver also reads
        // the NiCamera itself: solved before the swap, shots flew along the view
        // (the owner's log, 2026-11-30).
        if (g_aimSeen.load()) AutoAimDetour(shooter, g_aimDistance.load(), g_aimSighted.load());
        return g_launch(launch);
    } __finally {
        view::EndClean(s);
    }
}

void YawPitch(const Transform& t, Orientation o, double& yaw, double& pitch) {
    double f[3];
    Axis(t.rot, o, 0, f);
    yaw = std::atan2(f[0], f[1]) * 180.0 / 3.14159265358979323846;
    pitch = std::asin(std::fmax(-1.0, std::fmin(1.0, f[2]))) * 180.0 / 3.14159265358979323846;
}

// Where a shot went beside the clean aim and the view, once a second: the one
// line that tells a decoupled shot from one that follows the head.
void ReportShot(void* launch) {
    const ULONGLONG now = GetTickCount64();
    if (now - g_shotLoggedAt.load() < 1000) return;
    g_shotLoggedAt.store(now);
    const view::Shot s = view::LastShot();
    if (!s.valid) return;
    const auto at = reinterpret_cast<std::uintptr_t>(launch);
    const double yaw = g_mem.Or0<float>(at + g_fireCfg.yawAt) * 180.0 / 3.14159265358979323846;
    const double pitch = g_mem.Or0<float>(at + g_fireCfg.pitchAt) * 180.0 / 3.14159265358979323846;
    double cy, cp, vy, vp;
    YawPitch(s.clean, s.orientation, cy, cp);
    YawPitch(s.view, s.orientation, vy, vp);
    log::Line("aim: shot launched at yaw %.2f pitch %.2f; the clean aim is yaw %.2f pitch %.2f, the view yaw %.2f pitch %.2f",
              yaw, pitch, cy, cp, vy, vp);
}

std::uintptr_t LaunchDetour(void* launch) {
    void* shooter = launch ? reinterpret_cast<void*>(g_mem.Ptr(reinterpret_cast<std::uintptr_t>(launch) + g_fireCfg.shooterAt))
                           : nullptr;
    if (!IsPlayer(shooter)) return g_launch(launch);
    const std::uintptr_t r = LaunchClean(launch, shooter);
    ReportShot(launch);
    return r;
}

// Runs every frame, so it is not swapped: the cached point is solved again
// from the clean camera when a shot is built. Its arguments are kept for that.
void* AutoAimDetour(void* actor, float distance, char sighted) {
    const bool player = IsPlayer(actor);
    if (player) {
        g_aimDistance.store(distance);
        g_aimSighted.store(sighted);
        g_aimSeen.store(true);
    }
    const bool outer = t_solvingForPlayer;
    t_solvingForPlayer = player;
    __try {
        return g_autoAim(actor, distance, sighted);
    } __finally {
        t_solvingForPlayer = outer;
    }
}

// The solver picks the actor nearest the screen centre, which the HUD names
// and an aimed weapon acts on; for the player it is handed a copy of the
// camera standing at the clean aim, so nothing the renderer reads is written.
constexpr std::size_t kCameraCopy = 0x200;

std::uintptr_t BoundDetour(void* camera, const float* bound, float* nearPoint, float* farPoint, float tolerance) {
    alignas(16) std::uint8_t copy[kCameraCopy];
    if (t_solvingForPlayer && view::CleanCopy(reinterpret_cast<std::uintptr_t>(camera), copy, sizeof(copy)))
        return g_bound(copy, bound, nearPoint, farPoint, tolerance);
    return g_bound(camera, bound, nearPoint, farPoint, tolerance);
}

using CastFn = void* (*)(void*, void*, const float*, const float*, int);
CastFn g_cast = nullptr;
bool g_loggedCast = false;

void* CastDetour(void* caster, void* cell, const float* origin, const float* direction, int layer) {
    const view::Shot s = view::LastShot();
    if (!s.valid || !origin || !direction || !IsViewAxisRay(origin, direction, s.view, s.orientation))
        return g_cast(caster, cell, origin, direction, layer);
    double f[3];
    Axis(s.clean.rot, s.orientation, 0, f);
    const float cleanOrigin[4] = {static_cast<float>(s.clean.t[0]), static_cast<float>(s.clean.t[1]),
                                  static_cast<float>(s.clean.t[2]), 0};
    const float cleanDirection[4] = {static_cast<float>(f[0]), static_cast<float>(f[1]), static_cast<float>(f[2]), 0};
    if (!g_loggedCast) {
        g_loggedCast = true;
        log::Line("aim: activation cast along the clean aim (%.3f %.3f %.3f) in place of the view (%.3f %.3f %.3f)",
                  cleanDirection[0], cleanDirection[1], cleanDirection[2], direction[0], direction[1], direction[2]);
    }
    return g_cast(caster, cell, cleanOrigin, cleanDirection, layer);
}

}  // namespace

void InstallPick(std::uintptr_t at) { Hook(at, reinterpret_cast<void*>(&PickDetour), &g_pick, "the crosshair pick"); }

void InstallFire(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const code::Fire& fire, bool cleanAutoAim) {
    const auto player = FindRtti(mem, map, "PlayerCharacter");
    if (!player) throw std::runtime_error("the shot is the player's by PlayerCharacter's vtable, and the module has none");
    g_playerVtable = player->vtable;
    g_fireCfg = fire;
    Hook(map.base + fire.boundToScreen, reinterpret_cast<void*>(&BoundDetour), &g_bound, "the auto-aim projection");
    Hook(map.base + fire.autoAim, reinterpret_cast<void*>(&AutoAimDetour), &g_autoAim, "the auto-aim solver");
    Hook(map.base + fire.launch, reinterpret_cast<void*>(&LaunchDetour), &g_launch, "the projectile launch");
    log::Line("aim: the player's shots are built from the clean camera (launch RVA 0x%X, auto-aim solver RVA 0x%X solved "
              "again from it, its actor picked through RVA 0x%X %s; shooter at +0x%llX, yaw +0x%llX, pitch +0x%llX)",
              fire.launch, fire.autoAim, fire.boundToScreen,
              cleanAutoAim ? "from the clean camera" : "from the drawn camera, as the camera's world to camera matrix was not found",
              static_cast<unsigned long long>(fire.shooterAt), static_cast<unsigned long long>(fire.yawAt),
              static_cast<unsigned long long>(fire.pitchAt));
}

void InstallActivate(std::uintptr_t at) {
    Hook(at, reinterpret_cast<void*>(&CastDetour), &g_cast, "the activation caster");
}

}  // namespace uht::creation::aim
