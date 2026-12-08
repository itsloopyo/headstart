// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "game_fov.h"
#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/unreal/ue_reflection.h>

// [[module]] unreal.weird_west.steering: Weird West steered through the
// [first_person] view. The game moves its character along its own top-down
// camera's heading and turns it to its aim cursor. Here the mouse (raw input,
// read from the game window) turns the view; each move the controller hands its
// ModifyMoveInput event is turned from the camera's yaw to the view's, so the
// movement keys walk along the view; and the controller's rotation is set to the
// view's yaw after its Blueprint tick, so the character faces the view; while
// aiming it is turned on until the game's shot leaves towards the point the
// view looks at. The cursor is pinned inside the window, where the view looks,
// and the game's own mouse position answers that point, so its aim cross is
// drawn there.
namespace uht::weird_west {

namespace cu = ::cameraunlock::unreal;

inline constexpr const char* kModuleName = "unreal.weird_west.steering";

// Finds the fields and functions it uses and starts reading the mouse. Throws
// when the build lacks one.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code);

// Why the first-person view must stay the game's, once the mouse could not be
// read from the game window or the controller's moves could not be followed;
// empty until then. Game thread.
const std::string& Rejected();

// Game thread, a new frame of `player` about to be drawn from the eye: the way
// the view faces, turned by the mouse since the last frame. Back from a gate
// that held it, the same character faces where it last did.
cu::FRotator Facing(int player, std::uintptr_t controller, std::uintptr_t pawn);

// Game thread: the way the character faces, level; where the view starts when
// first person comes on, so what the camera flies in to.
cu::FRotator CharacterFacing(std::uintptr_t pawn);

// Where a line first meets the world; nothing when it meets nothing. Game thread.
using Trace = std::function<std::optional<cu::FVector>(const cu::FVector& from, const cu::FVector& to)>;

// One player's new frame, once its view is settled.
struct Frame {
    int player = 0;
    std::uintptr_t controller = 0;
    std::uintptr_t pawn = 0;
    bool drawn = false;        // drawn from the eye; false hands the mouse and the camera back to the game
    bool switchedOff = false;  // not drawn because first person is switched off, not because a gate held it
    cu::FVector eye{};         // the clean eye and facing, which the game is steered and aimed by
    cu::FRotator facing{};
    cu::FVector view{};        // what is drawn: the clean view with the head pose on it
    cu::FRotator viewRotation{};
    double fov = 0;  // degrees, on fovAxis
    ::cameraunlock::camera::FovAxis fovAxis = ::cameraunlock::camera::FovAxis::Horizontal;
    HWND window = nullptr;
};

// Game thread, every new frame of every player.
void Settled(const Frame& frame, const Trace& trace);

}  // namespace uht::weird_west
