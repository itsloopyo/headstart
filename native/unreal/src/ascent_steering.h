// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cmath>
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

// Where the gun of the character at `pawn` would fire from. The game keeps the place and the rotation of the last shot (weapon
// +0x9e0, +0x9d0), and takes the sideways distance from that place out of GetFireStartPoint's answer, `told`. Between shots
// that rotation is not the aim's, so after a walk the answer was 4.8 m off. Its height is right.
inline cu::FVector FiresFrom(const cu::FVector& pawn, const cu::FVector& told) { return {pawn.X, pawn.Y, told.Z}; }

// Where our own question to the gun is asked from, in `from` for as long as this lives. Left there, the game's own shots
// would start from it too.
class AskedFrom {
public:
    AskedFrom(std::optional<cu::FVector>& from, const cu::FVector& pawn) : from_(from) { from_ = pawn; }
    ~AskedFrom() { from_.reset(); }
    AskedFrom(const AskedFrom&) = delete;
    AskedFrom& operator=(const AskedFrom&) = delete;

private:
    std::optional<cu::FVector>& from_;
};

// How far a shot from `start`, whose line ends at `end`, is followed for a mark in the world. A player on the mouse aims at
// `cursor`, the point under it at the height of the gun, and the game's own ring is there however far the shot goes on.
inline cu::FVector ShotUpTo(const cu::FVector& start, const cu::FVector& end, const std::optional<cu::FVector>& cursor) {
    if (!cursor) return end;
    const double whole = std::hypot(end.X - start.X, end.Y - start.Y, end.Z - start.Z);
    const double wanted = std::hypot(cursor->X - start.X, cursor->Y - start.Y, cursor->Z - start.Z);
    if (!(wanted < whole)) return end;
    const double part = wanted / whole;
    return {start.X + (end.X - start.X) * part, start.Y + (end.Y - start.Y) * part, start.Z + (end.Z - start.Z) * part};
}

// What shows the aim of a player who stands inside the game and sees it by the game's own camera.
struct FromAbove {
    bool ringAway = false;  // the game's ring and arrow are hidden
    bool mark = false;
};
// `gun` is whether one is out, `ring` whether the game shows its pad ring. A mark takes the ring's place at all times but
// while the camera flies to the eye or back, when the cursor lies where neither view aims.
constexpr FromAbove ShowsFromAbove(bool plays, bool gun, bool gamepad, bool ring, bool flying) {
    const bool aims = plays && gun && (!gamepad || ring);
    return {aims, aims && !flying};
}

// Game thread, after Settled: where player one's shot lands while they stand inside the game and see it by its own camera. The
// game's ring is on the HUD's panel, which hangs level, while its camera looks down at the floor: they were 31 degrees
// apart in the game's first room. So a mark in the world shows it and the ring is hidden. Nothing with no gun out, and on
// a pad while the game shows no ring.
std::optional<cu::FVector> ShotFromAbove();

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
