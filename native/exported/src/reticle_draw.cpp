// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The crosshair as the game draws it: by the points one draw call places, or
// by the vertices it writes between a lock and an unlock.

#include <cmath>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "hooks.h"
#include "reticle_parts.h"
#include "view_hook.h"

namespace uht::exported::reticle::detail {
namespace {

namespace log = ::cameraunlock::logging;
using namespace types;

// Set on the thread drawing the crosshair, for the length of its draw: every
// other point the game places goes through untouched.
thread_local bool t_moving = false;
// Vertices: what the crosshair's lock handed out on this thread, for its
// unlock: the lock owns the memory, so the rewrite is bounded by what it gave.
thread_local std::uint64_t t_lockedStream = 0;
thread_local std::uint8_t* t_locked = nullptr;
thread_local std::uint32_t t_lockedCount = 0, t_lockedStride = 0;
void ClearLocked() {
    t_locked = nullptr;
    t_lockedStream = 0;
    t_lockedCount = t_lockedStride = 0;
}
thread_local float t_dx = 0, t_dy = 0;

// --- Points ------------------------------------------------------------------

std::uint64_t DrawHook(int slot, std::uint64_t* args) {
    const BoundReticle& r = *g.reticle;
    const Runtime rt = view::RuntimeFor(args, r.hookParams.size());
    double width = 0, height = 0;
    if (!Screen(rt, width, height)) return hooks::CallOriginal(slot, args);
    const std::optional<view::Drawn> drawn = view::LastDrawn();
    if (!drawn || !(drawn->fov > 0)) return hooks::CallOriginal(slot, args);
    // Vertices: the aim cast's own distance or nothing, as the port does: a
    // frame the cast gives no distance draws the crosshair where the game does.
    if (!r.spec.lock.empty() && r.distance) {
        const auto units = r.distance->Number(rt);
        if (!units || !std::isfinite(*units) || !(*units > 0)) {
            if (!g.loggedDistance) {
                g.loggedDistance = true;
                log::Line("reticle: %s read %s; the crosshair stays where the game draws it that frame", r.spec.distance->text.c_str(),
                          units ? std::to_string(*units).c_str() : "nothing");
            }
            return hooks::CallOriginal(slot, args);
        }
    }
    const std::optional<Offset> at = CleanAim(*drawn, rt, width, height);
    if (!at) return 0;
    t_dx = static_cast<float>(at->x);
    t_dy = static_cast<float>(at->y);
    t_moving = true;
    const std::uint64_t result = hooks::CallOriginal(slot, args);
    t_moving = false;
    ClearLocked();
    return result;
}

std::uint64_t PointHook(int slot, std::uint64_t* args) {
    if (t_moving) {
        const BoundReticle& r = *g.reticle;
        args[r.spec.x] = BitsOf(FloatOf(args[r.spec.x]) + t_dx, args[r.spec.x]);
        args[r.spec.y] = BitsOf(FloatOf(args[r.spec.y]) + t_dy, args[r.spec.y]);
    }
    return hooks::CallOriginal(slot, args);
}

// --- Vertices ----------------------------------------------------------------
// Ported from stalker-shadow-of-chornobyl-enhanced-edition-headtracking
// src/reticle_hook.cpp.

bool g_loggedVertexMismatch = false;

// The pixel x and y lead each vertex: two floats.
constexpr std::uint32_t kVertexPixelBytes = 8;

std::uint64_t LockHook(int slot, std::uint64_t* args) {
    const std::uint64_t result = hooks::CallOriginal(slot, args);
    const auto count = static_cast<std::uint32_t>(args[1]), stride = static_cast<std::uint32_t>(args[2]);
    const bool take = t_moving && result && stride >= kVertexPixelBytes;
    t_locked = take ? reinterpret_cast<std::uint8_t*>(result) : nullptr;
    t_lockedStream = take ? args[0] : 0;
    t_lockedCount = take ? count : 0;
    t_lockedStride = take ? stride : 0;
    return result;
}

std::uint64_t UnlockHook(int slot, std::uint64_t* args) {
    // Only the stream the lock handed the vertices out of.
    if (t_moving && t_locked && args[0] == t_lockedStream) {
        const auto count = static_cast<std::uint32_t>(args[1]), stride = static_cast<std::uint32_t>(args[2]);
        const std::uint32_t movable = MovableVertices(t_lockedCount, t_lockedStride, count, stride);
        if (movable == 0 && count != 0 && !g_loggedVertexMismatch) {
            g_loggedVertexMismatch = true;
            log::Line("reticle: the crosshair locked %u vertices of %u bytes and unlocked %u of %u; it stays where the game puts it",
                      t_lockedCount, t_lockedStride, count, stride);
        }
        for (std::uint32_t i = 0; i < movable; ++i) {
            float* xy = reinterpret_cast<float*>(t_locked + static_cast<std::size_t>(i) * stride);
            xy[0] += t_dx;
            xy[1] += t_dy;
        }
    }
    ClearLocked();
    return hooks::CallOriginal(slot, args);
}

}  // namespace

int InstallVertices(const BoundReticle& reticle, int firstSlot) {
    hooks::Reserve(firstSlot, 3);
    hooks::Detour(firstSlot, reticle.hook.address,
                  hooks::ShapeOf(reticle.hookParams, reticle.hook.sig.type, reticle.hook.undecorated), &DrawHook, reticle.spec.hook);
    hooks::Redirect(firstSlot + 1, reticle.lock.address, reticle.lockSites, hooks::ShapeOf({kThis, kU32, kU32, kPtr}, kPtr, reticle.lock.undecorated),
                    &LockHook, reticle.spec.lock);
    hooks::Redirect(firstSlot + 2, reticle.unlock.address, reticle.unlockSites,
                    hooks::ShapeOf({kThis, kU32, kU32}, kVoid, reticle.unlock.undecorated), &UnlockHook, reticle.spec.unlock);
    log::Line("reticle: the vertices %s locks are moved onto the aim at %s", reticle.spec.hook.c_str(), reticle.spec.unlock.c_str());
    return firstSlot + 3;
}

int InstallPoints(const BoundReticle& reticle, int firstSlot) {
    hooks::Reserve(firstSlot, 2);
    hooks::Detour(firstSlot, reticle.hook.address, hooks::ShapeOf(reticle.hookParams, reticle.hook.sig.type, reticle.hook.undecorated),
                  &DrawHook, reticle.spec.hook);
    hooks::Detour(firstSlot + 1, reticle.point.address,
                  hooks::ShapeOf(reticle.pointParams, reticle.point.sig.type, reticle.point.undecorated), &PointHook, reticle.spec.point);
    log::Line("reticle: %s detoured, and the %s calls it makes move onto the aim", reticle.spec.hook.c_str(), reticle.spec.point.c_str());
    return firstSlot + 2;
}

}  // namespace uht::exported::reticle::detail
