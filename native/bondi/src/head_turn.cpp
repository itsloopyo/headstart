// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_turn.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>

#include <Windows.h>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "head_look.h"
#include "layout.h"

namespace uht::bondi::head {
namespace {

namespace log = ::cameraunlock::logging;

// How far from the camera the game puts its own target, standing: 6.4 m in a
// running game. A held look aims as far, so the head does not jump when the
// game's look gives way to it; the distance is kept from the game's target
// whenever the game looks.
constexpr double kGameAheadM = 6.4;
// A turn this far is logged once, as proof the look-at follows the head.
constexpr double kLoggedDeg = 10.0;

using UpdateFn = void(__fastcall*)(std::uint8_t* node, void* edx, float dt);

scan::Image g_image;
// The node's fields and states, read off its constructor and update (layout.cpp FindHead).
layout::Head g_head;
UpdateFn g_update = nullptr;
std::atomic<bool> g_started{false};
// The last node checked, and whether it was a look-at node.
std::atomic<const std::uint8_t*> g_checkedNode{nullptr};
std::atomic<bool> g_checkedGood{false};

// The node updates on a worker thread (seen in game, 2026-11-23), not the one
// the frame is drawn on. These are shared between the two under the lock; the
// node's own fields are the game's, and are written under it only so the
// render frame never writes while the update is running.
std::mutex g_lock;
bool g_turned = false;
Transform g_clean, g_drawn;
double g_gameAheadM = kGameAheadM;
std::uint8_t* g_heldNode = nullptr;
int g_inFlight = 0;
bool g_turnLogged = false;

float* Floats(std::uint8_t* node, std::size_t at) { return reinterpret_cast<float*>(node + at); }

std::uint8_t* PlayerNode() {
    const std::uint8_t* list = *g_head.actors.list;
    if (!list) return nullptr;
    std::uint8_t* player = *reinterpret_cast<std::uint8_t* const*>(list + g_head.actors.player);
    if (!player) return nullptr;
    std::uint8_t* node = *reinterpret_cast<std::uint8_t**>(player + g_head.nodeAt);
    if (!node) return nullptr;
    if (node != g_checkedNode.load()) {
        // The offset is read off code a patch may move, so what it finds is
        // read only once it shows it is an object.
        MEMORY_BASIC_INFORMATION m;
        const bool readable = VirtualQuery(node, &m, sizeof m) && m.State == MEM_COMMIT &&
                              (m.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READWRITE)) && !(m.Protect & PAGE_GUARD);
        const char* name = readable ? scan::ClassName(g_image, node) : "pointer to nothing readable";
        const bool good = std::strcmp(name, layout::kHeadLookAtNodeClass) == 0;
        if (!good) log::Line("head: the player's actor holds a %s at +0x%x, not a look-at node; the head is left to the game", name, g_head.nodeAt);
        g_checkedGood = good;
        g_checkedNode = node;
    }
    return g_checkedGood ? node : nullptr;
}

V3 Target(std::uint8_t* node) {
    const float* t = Floats(node, g_head.target);
    return {t[0], t[1], t[2]};
}

void SetTarget(std::uint8_t* node, const V3& p) {
    float* t = Floats(node, g_head.target);
    t[0] = static_cast<float>(p.x);
    t[1] = static_cast<float>(p.y);
    t[2] = static_cast<float>(p.z);
    t[3] = 1.0f;
}

double Turn() { return g_turned ? TurnDeg(g_clean, g_drawn) : 0.0; }

bool Ours(std::uint8_t* node) { return node == g_heldNode && node[g_head.state] == g_head.states.held; }

void Hold(std::uint8_t* node, double deg) {
    SetTarget(node, Add(g_clean.position, Scale(g_drawn.forward, g_gameAheadM)));
    *Floats(node, g_head.strength) = static_cast<float>(HeldStrength(deg));
    node[g_head.state] = g_head.states.held;
    g_heldNode = node;
}

void __fastcall HookUpdate(std::uint8_t* node, void* edx, float dt) {
    if (node != PlayerNode()) return g_update(node, edx, dt);
    float saved[4];
    bool restore = false;
    double turned = 0;
    {
        std::lock_guard lock(g_lock);
        const double deg = Turn();
        const bool ours = Ours(node);
        if (node == g_heldNode && !ours) g_heldNode = nullptr;
        const V3 target = Target(node);
        switch (Decide(g_head.states, node[g_head.state], Finite(target), ours, g_turned, deg)) {
            case Act::TurnGames: {
                const double ahead = Length(Sub(target, g_clean.position));
                if (ahead > 1 && ahead < 50) g_gameAheadM = ahead;
                std::memcpy(saved, Floats(node, g_head.target), sizeof saved);
                SetTarget(node, TurnedAsDrawn(g_clean, g_drawn, g_clean.position, target));
                Floats(node, g_head.target)[3] = saved[3];
                restore = true;
                turned = deg;
                break;
            }
            case Act::Hold:
                Hold(node, deg);
                turned = deg;
                break;
            case Act::Release:
                node[g_head.state] = g_head.states.fadingOut;
                g_heldNode = nullptr;
                break;
            case Act::Pass:
                break;
        }
        ++g_inFlight;
    }
    g_update(node, edx, dt);
    std::lock_guard lock(g_lock);
    // The game writes its own target before each update, so its target is put
    // back for whatever reads it until then.
    if (restore) std::memcpy(Floats(node, g_head.target), saved, sizeof saved);
    --g_inFlight;
    if (!g_turnLogged && turned >= kLoggedDeg) {
        g_turnLogged = true;
        log::Line("head: the player's look-at node was aimed %.0f degrees off the game's view for its update", turned);
    }
}

}  // namespace

void Start(const scan::Image& image) {
    g_image = image;
    g_head = layout::FindHead(image);
    cameraunlock::hooks::InstallHookOrThrow(g_head.update, reinterpret_cast<void*>(&HookUpdate), reinterpret_cast<void**>(&g_update), "the look-at node's update");
    g_started = true;
    log::Line("head: the player's look-at node is at +0x%x of the actor, its update hooked at +0x%x; its target at +0x%x, held strength at +0x%x, "
              "state at +0x%x (off %u, fading in %u, fading out %u, on %u, held %u)",
              g_head.nodeAt, static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(g_head.update) - image.base), g_head.target, g_head.strength,
              g_head.state, g_head.states.off, g_head.states.fadingIn, g_head.states.fadingOut, g_head.states.on, g_head.states.held);
}

void Frame(const Transform* clean, const Transform* drawn) {
    if (!g_started) return;
    std::uint8_t* node = PlayerNode();
    std::lock_guard lock(g_lock);
    g_turned = clean && drawn;
    if (g_turned) {
        g_clean = *clean;
        g_drawn = *drawn;
    }
    // A look held on a node that is no longer the player's may be on an actor
    // the game has since let go of, so it is forgotten rather than written.
    if (g_heldNode && node && g_heldNode != node) {
        g_heldNode = nullptr;
        log::Line("head: the player's look-at node went while its look was held; that node's look is left as it was");
    }
    // The game does not update a node it has let go of, so the first frame of
    // a turn holds it here, and its update takes it from there.
    const double deg = Turn();
    if (node && g_inFlight == 0 && node[g_head.state] == g_head.states.off && deg > kStartDeg) Hold(node, deg);
}

}  // namespace uht::bondi::head
