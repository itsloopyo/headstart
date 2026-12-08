// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "crosshair.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_map>

#include <cameraunlock/hooks/hw_breakpoint.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::avalanche2::crosshair {
namespace {

namespace log = ::cameraunlock::logging;
namespace breakpoint = ::cameraunlock::hooks::hw_breakpoint;

using TargetFn = void(__fastcall*)(void* ignored, void* edx, float* x, float* y);
// The projection takes no object of its own: it overwrites ecx before any use.
using ProjectFn = bool(__fastcall*)(void* ignored, void* edx, const float* point, float* out, int unchecked);
using NotifyFn = void(__fastcall*)(void* notify, void* edx, int attribute, float* vector);

found::Crosshair g_c;
found::Player g_player;
found::Manager g_manager;
NotifyFn g_notify = nullptr;

SRWLOCK g_drawnLock = SRWLOCK_INIT;
Drawn g_drawn;

// How far ahead of the drawn eye the shot must be to be put on the HUD, m.
constexpr double kShotInFront = 0.1;
// Where the clean aim is put when the aim control holds no point: this far
// along it, which no lean can shift by a pixel.
constexpr double kNoPointM = 1000.0;
// Far off the HUD in every direction, where the game itself parks its aim
// cross when there is no aim (GetAimCrossPos's 10000): for a shot behind the
// drawn eye.
constexpr float kOffHud = 10000.0f;
// A drawn view older than this was left by a camera that no longer updates
// (a load, the map, the pause menu), and places nothing.
constexpr ULONGLONG kDrawnFreshMs = 250;

// The depth the script just read, on the thread it read it on; the next
// position change on that thread is the crosshair's.
thread_local bool t_armed = false;
thread_local float t_depth = 0;

// Each crosshair node met, by its INotify (the vector handed with it may be
// a fresh copy of the node's position each time): the place the HUD gave it
// and where the backend last put it.
struct Node {
    float authored[2] = {};
    float written[2] = {};
};
thread_local std::unordered_map<void*, Node> t_nodes;
// Nodes a HUD reload left behind stay in the map; this many is far past any
// session's reloads, and the map then starts again from what each node holds.
constexpr std::size_t kMostNodes = 256;
// How far the last crosshair placed was moved off the HUD's place, and the
// grapple target's place in the crosshair's space this frame.
thread_local float t_moved[2] = {};
thread_local float t_target[2] = {};

// On the script's own thread, at the instruction about to read the depth back
// from its own stack frame.
void DepthRead(CONTEXT& context) {
    t_depth = *reinterpret_cast<const float*>(static_cast<std::uintptr_t>(context.Ebp) - 4);
    t_armed = true;
}

// The camera the HUD's projection and the grapple target's place read through
// the camera manager without a check, or 0 while there is none.
std::uintptr_t MainCamera() {
    const std::uintptr_t manager = game::Read<std::uintptr_t>(game::At(g_manager.instance)).value_or(0);
    return manager ? game::Read<std::uintptr_t>(manager + g_manager.main).value_or(0) : 0;
}

// Where the clean aim lands on the HUD as the game projects it from the view
// it drew, or false while nothing is posed or the player does not read.
bool Shot(const Drawn& view, float (&out)[2]) {
    if (!view.posed || GetTickCount64() - view.atMs > kDrawnFreshMs || !MainCamera()) return false;
    const std::uintptr_t globals = game::Read<std::uintptr_t>(game::At(g_player.globals)).value_or(0);
    const std::uintptr_t player = globals ? game::Read<std::uintptr_t>(globals + g_player.player).value_or(0) : 0;
    const std::uintptr_t aim = player ? game::Read<std::uintptr_t>(player + g_c.aimControl).value_or(0) : 0;
    const std::optional<std::int32_t> aimed = aim ? game::Read<std::int32_t>(aim + g_c.aimFlag) : std::nullopt;
    float point[3];
    if (!aimed || (*aimed && !cameraunlock::memory::SafeCopy(point, aim + g_c.aimPoint, sizeof point))) return false;
    const V3 shot = *aimed ? V3{point[0], point[1], point[2]} : Add(view.cleanEye, Scale(view.cleanForward, kNoPointM));
    if (!Finite(shot)) return false;
    if (Dot(Sub(shot, view.eye), view.forward) < kShotInFront) {
        out[0] = out[1] = kOffHud;
        return true;
    }
    const float at[4] = {static_cast<float>(shot.x), static_cast<float>(shot.y), static_cast<float>(shot.z), 1.0f};
    if (!reinterpret_cast<ProjectFn>(game::At(g_c.project))(nullptr, nullptr, at, out, 1)) return false;
    return std::isfinite(out[0]) && std::isfinite(out[1]);
}

void Place(void* notify, float* vector) {
    // The script never sets x or y, so the place the HUD gave the crosshair is
    // what it holds until the backend first moves it, and again whenever it
    // holds anything but where the backend last put it (a new presentation,
    // or a new node where an old one was).
    if (t_nodes.size() >= kMostNodes && !t_nodes.count(notify)) {
        log::Line("crosshair: %zu crosshair nodes met on this thread; the list starts again", t_nodes.size());
        t_nodes.clear();
    }
    const auto [it, isNew] = t_nodes.try_emplace(notify);
    Node& node = it->second;
    if (isNew || vector[0] != node.written[0] || vector[1] != node.written[1]) {
        node.authored[0] = vector[0];
        node.authored[1] = vector[1];
        log::Line("crosshair: the HUD put the crosshair node %p at (%.1f, %.1f)", notify, vector[0], vector[1]);
    }
    AcquireSRWLockShared(&g_drawnLock);
    const Drawn view = g_drawn;
    ReleaseSRWLockShared(&g_drawnLock);
    float shot[2] = {};
    const bool on = Shot(view, shot);
    t_moved[0] = on ? shot[0] : 0.0f;
    t_moved[1] = on ? shot[1] : 0.0f;
    vector[0] = node.authored[0] + t_moved[0];
    vector[1] = node.authored[1] + t_moved[1];
    node.written[0] = vector[0];
    node.written[1] = vector[1];
    t_target[0] = t_target[1] = std::numeric_limits<float>::quiet_NaN();
    if (on) reinterpret_cast<TargetFn>(game::At(g_c.target))(nullptr, nullptr, &t_target[0], &t_target[1]);
#ifdef UHT_DEV_INPUT
    static thread_local ULONGLONG said = 0;
    if (GetTickCount64() - said > 1000) {
        said = GetTickCount64();
        log::Line("probe: crosshair depth %.2f, posed %d, on %d, moved (%.1f, %.1f), grapple target (%.1f, %.1f)", t_depth, view.posed, on, t_moved[0],
                  t_moved[1], t_target[0], t_target[1]);
    }
#endif
}

// A node's position the HUD's script changed, before it reaches the node.
// Nothing tells the crosshair from other nodes but order: it is the first
// position change on the script's thread after the depth's read, holding that
// depth. The grapple and dual markers inside the crosshair are put at the
// grapple target's place, which the game projects through the drawn view
// already, so the crosshair's move comes off them.
void __fastcall Notify(void* notify, void* edx, int attribute, float* vector) {
    if (attribute == static_cast<int>(g_c.position)) {
        if (t_armed) {
            t_armed = false;
            if (std::memcmp(&vector[2], &t_depth, sizeof t_depth) == 0) Place(notify, vector);
        } else if ((t_moved[0] != 0 || t_moved[1] != 0) && vector[0] == t_target[0] && vector[1] == t_target[1]) {
            vector[0] -= t_moved[0];
            vector[1] -= t_moved[1];
        }
    }
    g_notify(notify, edx, attribute, vector);
}

}  // namespace

void SetDrawn(const Drawn& drawn) {
    AcquireSRWLockExclusive(&g_drawnLock);
    g_drawn = drawn;
    g_drawn.atMs = GetTickCount64();
    ReleaseSRWLockExclusive(&g_drawnLock);
}

void Install(const found::Crosshair& crosshair, const found::Player& player, const found::Manager& manager) {
    g_c = crosshair;
    g_player = player;
    g_manager = manager;
    g_notify = reinterpret_cast<NotifyFn>(game::At(crosshair.notify));
    for (const std::uint32_t slot : crosshair.notifySlots)
        if (*reinterpret_cast<void* const*>(game::At(slot)) != reinterpret_cast<void*>(g_notify))
            throw std::runtime_error("an INotify vtable slot holds something other than CLuaObjectNode's INotify notify");
    for (const std::uint32_t slot : crosshair.notifySlots) {
        void* was = nullptr;
        game::SwapSlot(game::At(slot), reinterpret_cast<void*>(&Notify), &was, "a HUD node's INotify notify");
    }
    breakpoint::Set(0, game::At(crosshair.depthRead), &DepthRead);
    log::Line("crosshair: %zu HUD node vtable slots for a changed vector lead through the backend, and the crosshair depth's read (%p) is watched",
              crosshair.notifySlots.size(), reinterpret_cast<void*>(game::At(crosshair.depthRead)));
}

}  // namespace uht::avalanche2::crosshair
