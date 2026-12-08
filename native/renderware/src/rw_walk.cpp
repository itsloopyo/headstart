// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_walk.h"

#include <cstdint>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_hook.h"
#include "rw_live.h"

namespace uht::rw::walk {

namespace log = cameraunlock::logging;

namespace {

// The game's thread only: it runs both hooked functions.
struct State {
    profile::Walk walk;
    const first_person::Switch* fp = nullptr;
    Steering steering;
    // The ped the control function ran for, until the next velocity call.
    void* controlled = nullptr;
    bool logged = false;
};

State* g = nullptr;
void* g_control = nullptr;
void* g_velocity = nullptr;

using ControlFn = int(__thiscall*)(void* task, void* player, int quiet);
using VelocityFn = void(__thiscall*)(void* ped);

bool IsPlayer(void* ped) {
    const std::uintptr_t at = live::AddressOf(g->walk.player);
    return at && cameraunlock::memory::RangeReadable(at, 4) && *reinterpret_cast<void* const*>(at) == ped;
}

bool Steer() {
    float view = 0;
    if (live::Failed() || !g->fp->AtEye(view)) return false;
    float* const heading = live::WritableFloat(g->walk.heading);
    float* const goal = live::WritableFloat(g->walk.headingGoal);
    float* const x = live::WritableFloat(g->walk.shiftX);
    float* const y = live::WritableFloat(g->walk.shiftY);
    const std::optional<double> pushed = live::Number(g->walk.pushed);
    if (!heading || !goal || !x || !y || !pushed) return false;
    Ped ped{*heading, *goal, *x, *y};
    if (!g->steering.Steer(ped, view, *pushed > 0)) return false;
    *heading = ped.heading;
    *goal = ped.goal;
    *x = ped.x;
    *y = ped.y;
    if (!g->logged) {
        g->logged = true;
        log::Line("first person: the player's heading is held on the view and his walk laid along the keys");
    }
    return true;
}

int __fastcall Control(void* task, void*, void* player, int quiet) {
    const int result = reinterpret_cast<ControlFn>(g_control)(task, player, quiet);
    g->controlled = nullptr;
    if (IsPlayer(player))
        if (const float* const goal = live::WritableFloat(g->walk.headingGoal)) {
            g->steering.Controlled(*goal);
            g->controlled = player;
        }
    return result;
}

void __fastcall Velocity(void* ped, void*) {
    const bool controlled = g->controlled && g->controlled == ped;
    g->controlled = nullptr;
    if (controlled && !Steer()) g->steering.Rest();
    reinterpret_cast<VelocityFn>(g_velocity)(ped);
}

}  // namespace

void Install(const profile::Walk& walk, const first_person::Switch& fp) {
    g = new State();
    g->walk = walk;
    g->fp = &fp;
    HookFunction(walk.control, reinterpret_cast<void*>(&Control), g_control);
    HookFunction(walk.velocity, reinterpret_cast<void*>(&Velocity), g_velocity);
    log::Line("first person: the walk is steered between %s (%p) and %s (%p)", walk.control.c_str(),
              reinterpret_cast<void*>(live::FunctionAddress(walk.control)), walk.velocity.c_str(),
              reinterpret_cast<void*>(live::FunctionAddress(walk.velocity)));
}

}  // namespace uht::rw::walk
