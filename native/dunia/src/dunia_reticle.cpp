// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The shot the view notes, shared by every form of the crosshair, and the
// 64-bit builds' weapon reticle update (Far Cry 5, New Dawn, Far Cry 6). The
// event form is in dunia_reticle_event.cpp, the 32-bit forms in
// dunia_reticle_x86.cpp and dunia_reticle_magma_x86.cpp.

#include "dunia_reticle.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>
#include <cameraunlock/math/angle_utils.h>

#include "dunia_reticle_parts.h"
#include "dunia_update.h"
#include "aim_hold.h"

namespace uht::duniareticle {
namespace {

namespace log = ::cameraunlock::logging;
using cameraunlock::math::kRadToDeg;
using dunia::reticle::View;
using parts::kEdge;
using parts::Note;
using parts::Placed;
using parts::Shot;

constexpr float kRadToDegF = static_cast<float>(kRadToDeg);

using UpdateFn = void(__fastcall*)(void* weapon, float dt, void* player);
// The publish's return is passed through untouched: other callers of this
// setter may read rax.
using PublishFn = std::uintptr_t(__fastcall*)(void* property, const float* xy);

// How many different weapons running the update are named in the log.
constexpr int kWeaponsLogged = 4;
// The drawn projection is logged again once it has moved this far.
constexpr float kProjectionLogStepDeg = 5;

struct State {
    UpdateFn update = nullptr;
    PublishFn publish = nullptr;
    std::uint32_t position = 0, property = 0;
    bool insidePublish = false;
    float distanceM = 100.0f;

    std::mutex lock;
    Shot shot;

    std::atomic<int> logged{-1};
    // The tangent of half the drawn view's horizontal field, read off the
    // render camera after the builder ran (NoteProjection); 0 for none yet.
    std::atomic<float> projTanHalf{0};
    // The tangent last logged, -1 for none yet (NoteProjection).
    std::atomic<float> projectionLogged{-1};
    // The weapons the update has run for, counted to a few: the HUD
    // property belongs to each weapon, so only the player's is drawn.
    std::mutex weaponsLock;
    void* weapons[kWeaponsLogged] = {};
    int weaponCount = 0;
    // Set once kWeaponsLogged are named: every weapon's update, every frame,
    // then takes no lock.
    std::atomic<bool> weaponsFull{false};
    log::LogLimit placedLogs{24}, projectionLogs{16};
};

State g;

bool Same(const dunia::frame::V3& a, const dunia::frame::V3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// Where the crosshair goes for a weapon whose own place is `place`: moved by
// where the shot lands on the head-turned picture, or left as it is.
void Place(const float place[2], float out[2]) {
    out[0] = place[0];
    out[1] = place[1];
    const Shot shot = parts::LastShot();
    const bool fresh = parts::Fresh(shot);
    if (!fresh || !shot.turned) {
        Note(fresh ? Placed::Centred : Placed::Own, 0, 0, 0);
        return;
    }
    // With the eye where the game put it only the direction counts, and the
    // shot's distance cancels; with it moved, the traced distance places the
    // crosshair on what the shot meets.
    const std::optional<float> traced = shot.moved ? duniaupdate::AimDistance() : std::nullopt;
    const float distance = traced ? *traced : g.distanceM;
    if (!(shot.tanHalf > 0)) {
        Note(Placed::NoFov, 0, 0, 0);
        return;
    }
    if (const auto at = dunia::reticle::AimOnDrawn(shot.clean, shot.drawn, distance, shot.tanHalf, shot.aspect)) {
        // The weapon's own place is kept for what it adds of its own (the
        // gun's sway); the head-turned picture moves it by where the shot
        // lands there. The weapon's field is left alone: it is also what the
        // next update smooths from.
        out[0] = std::clamp(place[0] + (*at)[0], -kEdge, kEdge);
        out[1] = std::clamp(place[1] + (*at)[1], -kEdge, kEdge);
        Note(traced || !shot.moved ? Placed::Moved : Placed::MovedUntraced, (*at)[0], (*at)[1], distance);
        return;
    }
    Note(Placed::StraightBehind, 0, 0, 0);
}

// The weapon whose update runs on this thread, for the copy form's publish.
thread_local std::uint8_t* t_weapon = nullptr;

void __fastcall UpdateDetour(void* weapon, float dt, void* player) {
    auto* w = static_cast<std::uint8_t*>(weapon);
    if (g.insidePublish) {
        // The update's own publish, when it makes one, is moved by
        // PublishDetour; a call that returns early publishes nothing.
        std::uint8_t* const outer = t_weapon;
        t_weapon = w;
        g.update(weapon, dt, player);
        t_weapon = outer;
        return;
    }
    g.update(weapon, dt, player);
    float place[2];
    std::memcpy(place, w + g.position, sizeof(place));
    parts::NoteWeapon(weapon);
    float out[2];
    Place(place, out);
    g.publish(w + g.property, out);
}

std::uintptr_t __fastcall PublishDetour(void* property, const float* xy) {
    std::uint8_t* const w = t_weapon;
    if (!w || static_cast<std::uint8_t*>(property) != w + g.property) return g.publish(property, xy);
    parts::NoteWeapon(w);
    float out[2];
    Place(xy, out);
    return g.publish(property, out);
}

}  // namespace

namespace parts {

Shot LastShot() {
    std::lock_guard<std::mutex> hold(g.lock);
    return g.shot;
}

float DistanceM() { return g.distanceM; }
void SetDistance(double distanceCm) { g.distanceM = static_cast<float>(distanceCm / 100.0); }

void Note(Placed state, float x, float y, float distance) {
    if (g.logged.exchange(static_cast<int>(state)) == static_cast<int>(state)) return;
    const char* tail = g.placedLogs.Take();
    if (!tail) return;
    switch (state) {
        case Placed::Moved:
            log::Line("reticle: the crosshair follows the shot, moved %.3f %.3f of the frame, the shot %.1f m out%s", x, y, distance, tail);
            break;
        case Placed::MovedUntraced:
            log::Line("reticle: the crosshair follows the shot, moved %.3f %.3f of the frame, the shot taken %.1f m out (no trace answer yet)%s",
                      x, y, distance, tail);
            break;
        case Placed::MovedFar:
            log::Line("reticle: the crosshair follows the shot, moved %.3f %.3f of the frame, the shot taken as far away (no trace in this build)%s",
                      x, y, tail);
            break;
        case Placed::NoFov:
            log::Line("reticle: the crosshair is at the weapon's own place (no perspective projection read from the drawn view yet)%s", tail);
            break;
        case Placed::BadPlace:
            log::Line("reticle: the crosshair is at the weapon's own place (the script's place is not a number)%s", tail);
            break;
        case Placed::StraightBehind:
            log::Line("reticle: the crosshair is at the weapon's own place (the shot is straight behind the drawn eye)%s", tail);
            break;
        case Placed::Centred:
            log::Line("reticle: the crosshair is at the weapon's own place (the view is drawn as the game made it)%s", tail);
            break;
        case Placed::Own:
            log::Line("reticle: the crosshair is at the weapon's own place (no view drawn lately: a menu, a load)%s", tail);
            break;
    }
}

void NoteWeapon(void* weapon) {
    if (g.weaponsFull.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> hold(g.weaponsLock);
    if (g.weaponCount >= kWeaponsLogged) return;
    for (int i = 0; i < g.weaponCount; ++i)
        if (g.weapons[i] == weapon) return;
    g.weapons[g.weaponCount++] = weapon;
    if (g.weaponCount == kWeaponsLogged) g.weaponsFull.store(true, std::memory_order_relaxed);
    log::Line("reticle: weapon %p runs the reticle update (%d seen%s)", weapon, g.weaponCount,
              g.weaponCount == kWeaponsLogged ? ", no more are logged" : "");
}

void PlaceSent(Sent& st, SendFn send, std::uintptr_t owner, const float* scripted) {
    const ULONGLONG now = GetTickCount64();
    if (scripted) st.scriptedAt = now;
    else if (st.scriptedAt && now - st.scriptedAt <= kFreshMs) return;
    const Shot shot = LastShot();
    const bool fresh = Fresh(shot);
    // The script's place, sent with y down, as the game sends it.
    float base[2] = {0, 0};
    if (scripted) {
        base[0] = scripted[0];
        base[1] = -scripted[1];
    }
    if (fresh && shot.turned) {
        // The line the crosshair marks on the game's own picture: the middle,
        // or where a script put it.
        const auto aimed = dunia::reticle::Through(shot.clean, base[0], base[1], shot.tanHalf, shot.aspect);
        if (!aimed) {
            const bool fov = shot.tanHalf > 0 && shot.aspect > 0;
            Note(fov ? Placed::BadPlace : Placed::NoFov, 0, 0, 0);
        } else {
            // The shot taken as far away: the drawn view's rotation only.
            const View drawn{shot.clean.eye, shot.drawn.forward, shot.drawn.up};
            if (const auto at = dunia::reticle::AimOnDrawn(*aimed, drawn, g.distanceM, shot.tanHalf, shot.aspect)) {
                const float x = std::clamp((*at)[0], -kEdge, kEdge), y = std::clamp((*at)[1], -kEdge, kEdge);
                send(owner, x, y);
                st.sentOff = true;
                Note(Placed::MovedFar, (*at)[0], (*at)[1], 0);
                return;
            }
            Note(Placed::StraightBehind, 0, 0, 0);
        }
    } else {
        Note(fresh ? Placed::Centred : Placed::Own, 0, 0, 0);
    }
    // The game's own place: what a script's update sent already, or the
    // middle, sent once after a place off it.
    if (st.sentOff && !scripted) send(owner, 0, 0);
    st.sentOff = false;
}

}  // namespace parts

void Install(const dunia::reticle::Site& site, double distanceCm, bool breakpointOnly) {
    if (breakpointOnly && !site.event)
        throw std::runtime_error("only the event form's crosshair update can be reached without an inline hook");
    g.position = site.position;
    g.property = site.property;
    g.publish = reinterpret_cast<PublishFn>(site.publish);
    g.insidePublish = site.insidePublish;
    parts::SetDistance(distanceCm);
    cameraunlock::hooks::InitializeHooksOrThrow();
    if (site.event) {
        parts::InstallEvent(site, breakpointOnly);
        return;
    }
    cameraunlock::hooks::CreateHookOrThrow(site.update, &UpdateDetour, &g.update, "the weapon's reticle update");
    cameraunlock::hooks::EnableHookOrThrow(site.update, "the weapon's reticle update");
    if (site.insidePublish) {
        // g.publish becomes the trampoline, so every other caller of this
        // setter reaches the original unchanged. In Far Cry 5 (0xdaf1930) and
        // New Dawn (0xf573c80) it reads only rcx and rdx before its first call:
        // two arguments, as PublishFn has it.
        cameraunlock::hooks::CreateHookOrThrow(site.publish, &PublishDetour, &g.publish, "the HUD's float2 publish");
        cameraunlock::hooks::EnableHookOrThrow(site.publish, "the HUD's float2 publish");
    }
    log::Line("reticle: the weapon's reticle update hands the HUD where the shot lands on the drawn picture, traced up to %.0f m",
              g.distanceM);
}

bool MovesCrosshair() {
#if defined(_WIN64)
    return g.update != nullptr || parts::EventFormMoves();
#else
    return parts::X86Moves();
#endif
}

void NoteProjection(const dunia::reticle::Projection& read, float fovRad) {
    const float t = read.tanHalf ? static_cast<float>(*read.tanHalf) : 0.0f;
    g.projTanHalf.store(t, std::memory_order_relaxed);
    // The crosshair is placed on the head-turned picture through this angle. This runs on
    // every main view, held or not, so the brief hold lasts while the angle is unknown.
    if (MovesCrosshair() && !(t > 0))
        hold::HoldBriefly("crosshair", read.found > 0 ? "the render camera's perspective projections say different angles, so the drawn view's angle is not known"
                                                      : "no perspective projection was found in the render camera, so the drawn view's angle is not known");
    // The view NoteView just stored was built with this projection.
    {
        std::lock_guard<std::mutex> hold(g.lock);
        g.shot.tanHalf = t;
    }
    // Logged the first time, when it is found or lost, and when it has moved
    // more than a few degrees from the last logged, so a zoom logs a line or
    // two rather than one a frame.
    const float logged = g.projectionLogged.load(std::memory_order_relaxed);
    const bool first = logged < 0;
    const bool flipped = !first && ((t > 0) != (logged > 0));
    const bool moved = !first && t > 0 && logged > 0 && std::fabs(std::atan(t) - std::atan(logged)) * 2 > kProjectionLogStepDeg / kRadToDegF;
    if (!first && !flipped && !moved) return;
    g.projectionLogged.store(t, std::memory_order_relaxed);
    const char* tail = g.projectionLogs.Take();
    if (!tail) return;
    if (t > 0)
        log::Line("reticle: the drawn view's projection is %.1f degrees across (the camera's own field reads %.1f)%s", 2 * std::atan(t) * kRadToDeg,
                  fovRad * kRadToDeg, tail);
    else if (read.found > 0)
        log::Line("reticle: %d perspective projections in the render camera say different angles%s",
                  read.found, tail);
    else
        log::Line("reticle: no perspective projection found in the render camera%s", tail);
}

void NoteView(const View& clean, const View& drawn, float aspect) {
    if (!MovesCrosshair()) return;
    Shot s;
    s.clean = clean;
    s.drawn = drawn;
    s.tanHalf = g.projTanHalf.load(std::memory_order_relaxed);
    s.aspect = aspect;
    s.moved = !Same(clean.eye, drawn.eye);
    s.turned = s.moved || !(Same(clean.forward, drawn.forward) && Same(clean.up, drawn.up));
    s.at = GetTickCount64();
    {
        std::lock_guard<std::mutex> hold(g.lock);
        g.shot = s;
    }
    if (s.moved) duniaupdate::AskAim(clean.eye, clean.forward, g.distanceM);
}

}  // namespace uht::duniareticle
