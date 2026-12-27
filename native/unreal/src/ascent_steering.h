// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <functional>
#include <optional>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "game_fov.h"
#include <cameraunlock/memory/process_memory.h>
#include "skeleton.h"
#include <cameraunlock/unreal/ue_reflection.h>

// [[module]] unreal.the_ascent.steering: The Ascent steered and aimed through
// the [first_person] view. The game moves by its follow camera's yaw and aims
// at the world point under the mouse cursor, so the view's ControlRotation
// alone neither moves nor aims. Here the mouse (raw input) or the aim stick
// turns the view, and the game's own input handling is detoured to take that
// view: the movement direction, the desired aim yaw, the follow camera's
// rotation query (the radar), the weapon's aim point, the gun's aim point query,
// its fire start point and its laser sight's beam. The game draws its mouse
// crosshair at the cursor, so the cursor is held where the shot lands in the
// drawn picture. The character itself is changed for the eye by ascent_rig.h.
namespace uht::ascent {

namespace cu = ::cameraunlock::unreal;

inline constexpr const char* kModuleName = "unreal.the_ascent.steering";

// Whether a mark in the world shows a player who stands inside the game where they aim. Only the view from the eye aims
// along itself: over the shoulder the shot goes to the cursor, which the game's own ring is at.
constexpr bool MarkInWorld(bool steered, bool fromTheEye) { return !steered || fromTheEye; }

// Finds every function it detours and installs the detours. Throws when the
// build lacks a class, field or function, a search does not find exactly one,
// or a detour cannot be made.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
             skeleton::Animator& animator);

// True once the movement function was seen called with a fourth argument that
// is not the camera component its detour takes it for; the first-person view
// must then stay the game's. Any thread.
bool Rejected();

// Game thread, a new frame of `player` about to be drawn from the eye: the way
// the view faces, turned by the mouse or the aim stick since the last frame.
// Back from a gate that held it, the same character faces where it last did.
cu::FRotator Facing(int player, std::uintptr_t controller, std::uintptr_t pawn);

// Game thread: the way `player`'s character points, level: where the gun and
// torso aim, which while it stands can be well off its legs. The view starts
// there when first person comes on, so the camera flies in to it.
cu::FRotator CharacterFacing(int player, std::uintptr_t controller, std::uintptr_t pawn);

// Game thread, every frame of `player`: the yaw the character keeps while the
// camera flies between the game's and the eye, or nothing. The game aims at
// the world point under the mouse cursor, which sweeps round the character as
// the camera flies.
void KeepFacing(int player, std::uintptr_t controller, std::optional<double> yaw);

// Where a line first meets the world; nothing when it meets nothing. Game thread.
using Trace = std::function<std::optional<cu::FVector>(const cu::FVector& from, const cu::FVector& to)>;

// One player's new frame, once its view is settled.
struct Frame {
    int player = 0;
    std::uintptr_t controller = 0;
    std::uintptr_t pawn = 0;
    bool drawn = false;     // drawn from the eye; false hands the mouse and the aim back to the game
    bool switchedOff = false;  // not drawn because first person is switched off, not because a gate held it
    cu::FVector eye{};      // the clean eye and facing, which the game steers and aims by
    cu::FRotator facing{};
    cu::FVector view{};     // what is drawn: the clean view with the head pose on it
    cu::FRotator viewRotation{};
    double fov = 0;  // degrees, on fovAxis
    ::cameraunlock::camera::FovAxis fovAxis = ::cameraunlock::camera::FovAxis::Horizontal;
    HWND window = nullptr;
    bool inside = false;  // the player stands inside the game, and `view` is their head's
};

// Game thread, every new frame of every player: the aim point, and the cursor
// on where the shot lands in the drawn picture. `playing` answers whether no
// gate (a menu, a pause) holds the game now.
void Settled(const Frame& frame, const Trace& trace, const std::function<bool()>& playing);

}  // namespace uht::ascent
