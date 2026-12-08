// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <cstring>

#include "dunia_reticle_discovery.h"
#include "dunia_reticle_math.h"

// What the crosshair's forms share (dunia_reticle.h): the shot the view last
// noted, the log of where the crosshair was put, and the place sent to the HUD
// by the forms whose game sends it a message.
namespace uht::duniareticle::parts {

// A view older than this is not being drawn any more (a menu, a load, the
// head pose off), and the crosshair goes back to the weapon's own place.
inline constexpr ULONGLONG kFreshMs = 200;
// The crosshair is kept on the picture: the edge, where the shot lies off it.
inline constexpr float kEdge = 1.0f;

// The player's view as the game made it and as it is drawn, noted by the view
// hook once a frame, with the drawn projection's tangent of half its
// horizontal field (0 for none read yet).
struct Shot {
    dunia::reticle::View clean, drawn;
    float tanHalf = 0, aspect = 0;
    bool turned = false, moved = false;
    ULONGLONG at = 0;
};

Shot LastShot();
inline bool Fresh(const Shot& shot) { return shot.at && GetTickCount64() - shot.at <= kFreshMs; }

// How far down the clean aim the shot is traced, and where the mark goes when
// it hits nothing ([reticle] distance_m).
float DistanceM();
void SetDistance(double distanceCm);

// Where the crosshair was put, logged each time that changes.
enum class Placed { Own, Centred, Moved, MovedUntraced, MovedFar, NoFov, BadPlace, StraightBehind };
void Note(Placed state, float x, float y, float distance);

// The first few weapons (or crosshair components) the update runs for, logged.
void NoteWeapon(void* weapon);

// The forms whose game sends the HUD a message with the crosshair's place, and
// only while a script places it, the HUD keeping it at the middle otherwise:
// Blood Dragon's weapon update and Primal's crosshair component.
struct Sent {
    // When a script last placed the crosshair: another updater (the carried
    // gun beside a turret) sends nothing while it does. Game thread only.
    ULONGLONG scriptedAt = 0;
    // Whether the last place sent was off the middle, so the middle is sent
    // once when the head-turned view goes.
    bool sentOff = false;
};
using SendFn = void (*)(std::uintptr_t owner, float x, float y);

// After the game's own update for `owner`: sends where the shot's line meets
// the head-turned picture, the line through the middle of the game's own
// picture, or through `scripted` (x right, y up) when a script placed it this
// call. The shot is taken as far away (neither form has a trace): exact for
// the head's rotation, and with a lean off by the lean over the distance to
// what the shot hits.
void PlaceSent(Sent& st, SendFn send, std::uintptr_t owner, const float* scripted);

template <class T>
T Field(std::uintptr_t at) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(at), sizeof(v));
    return v;
}

// The event form (dunia_reticle_event.cpp), Install's for a site with an
// event; and whether it is in, by a detour or a breakpoint.
void InstallEvent(const dunia::reticle::Site& site, bool breakpointOnly);
bool EventFormMoves();

#if !defined(_WIN64)
// Whether a 32-bit form (dunia_reticle_x86.cpp, dunia_reticle_magma_x86.cpp)
// moves the crosshair.
bool X86Moves();
void SetX86Moves();
#endif

}  // namespace uht::duniareticle::parts
