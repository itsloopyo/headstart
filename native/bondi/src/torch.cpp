// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "torch.h"

#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "layout.h"
#include "live_light.h"

namespace uht::bondi::torch {
namespace {

namespace log = ::cameraunlock::logging;

// Found in LANoire.exe (Steam, file version 2675.1).
// TorchSystem's aim, stdcall(system, float dt, vec4* target), ret 0xc: called
// from TorchSystem's update (the function at 0x43c970), which writes the target to the
// system's +0x30 just before the call. It returns at once without the
// system's constraint (+0x20), the TorchSettings global or the actor's +0x5bc,
// and otherwise aims the constraint along the target less the torch's origin
// (0x43e971: the target read off its third argument, then the function at 0x440090). The
// caller tests the system's actor (+0xc) against the player list's +0x10.
// Those offsets are read off the aim and its call (layout.cpp FindTorch).

// Where the beam comes from, in the actor's rows: solved from the beam
// direction the aim kept (the constraint's +0x240, actor-local) against three
// targets in a running game (2026-11-23), which all met at this point within a
// centimetre: the torch hand, fitted in third person. The target is carried
// round it, so the beam turns at the hand by about the scaled turn: a 30
// degree head turn turned the kept beam 47 and 48 degrees either way in game,
// for 44 asked. In first person a 50 degree look down turned it 83 to 85, for
// 75 asked; the point is not fitted there. Carried round the camera instead,
// 6 m behind a target the game puts 2 m ahead of Cole, a 20 degree head turn
// swung the beam 70.
constexpr double kBeamRightM = 0.15, kBeamUpM = 1.20, kBeamAheadM = 0.45;

// A turn this far is logged once, as proof the torch follows the head.
constexpr double kLoggedDeg = 10.0;

using AimFn = void(__stdcall*)(std::uint8_t* system, float dt, float* target);

// The system's state, and its value while the torch is out and lit, read off
// its update's switch (layout.cpp FindTorch). In any other the aim is the game's.
layout::Torch g_torch;
AimFn g_aim = nullptr;

// Which thread the aim runs on is not measured, so these are shared with the
// frame under the lock.
std::mutex g_lock;
bool g_turned = false;
Transform g_clean, g_drawn;
bool g_turnLogged = false;

// The caller reads the same list unchecked right after the aim.
std::uint8_t* Player() { return *reinterpret_cast<std::uint8_t* const*>(*g_torch.actors.list + g_torch.actors.player); }

void __stdcall HookAim(std::uint8_t* system, float dt, float* target) {
    std::uint8_t* actor = *reinterpret_cast<std::uint8_t**>(system + g_torch.actor);
    if (actor != Player() || *reinterpret_cast<int*>(system + g_torch.state) != g_torch.lit) return g_aim(system, dt, target);
    float saved[4];
    std::memcpy(saved, target, sizeof saved);
    {
        std::lock_guard lock(g_lock);
        const V3 game{target[0], target[1], target[2]};
        // TorchSystem's constructor (the function at 0x43c510) starts the target at +inf,
        // the game's "no target".
        if (g_turned && Finite(game)) {
            const Transform body = ReadWorld(reinterpret_cast<const float*>(actor + g_torch.rows));
            const V3 hand = Add(body.position, Add(Scale(body.right, kBeamRightM), Add(Scale(body.up, kBeamUpM), Scale(body.forward, kBeamAheadM))));
            const V3 lit = TurnedLit(g_clean, g_drawn, hand, game, ::uht::view::LightMultiplier());
            target[0] = static_cast<float>(lit.x);
            target[1] = static_cast<float>(lit.y);
            target[2] = static_cast<float>(lit.z);
            const double deg = TurnDeg(g_clean, g_drawn);
            if (!g_turnLogged && deg >= kLoggedDeg && *reinterpret_cast<void**>(system + g_torch.constraint) && *reinterpret_cast<void**>(actor + g_torch.actorAimed)) {
                g_turnLogged = true;
                const V3 from = Sub(game, hand), to = Sub(lit, hand);
                const double c = Dot(from, to) / (Length(from) * Length(to));
                log::Line("torch: the player's lit torch was given a point to aim at carried %.0f degrees round its hand for a head turn of %.0f",
                          std::acos(c > 1 ? 1 : c < -1 ? -1 : c) * kRadToDeg, deg);
            }
        }
    }
    g_aim(system, dt, target);
    std::memcpy(target, saved, sizeof saved);
}

}  // namespace

void Start(const scan::Image& image) {
    g_torch = layout::FindTorch(image);
    cameraunlock::hooks::InstallHookOrThrow(g_torch.aim, reinterpret_cast<void*>(&HookAim), reinterpret_cast<void**>(&g_aim), "the torch's aim");
    log::Line("torch: the torch's aim hooked at +0x%x, the actor's rows at +0x%x, the system's state at +0x%x, lit %d",
              static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(g_torch.aim) - image.base), g_torch.rows, g_torch.state, g_torch.lit);
}

void Frame(const Transform* clean, const Transform* drawn) {
    std::lock_guard lock(g_lock);
    g_turned = clean && drawn;
    if (g_turned) {
        g_clean = *clean;
        g_drawn = *drawn;
    }
}

}  // namespace uht::bondi::torch
