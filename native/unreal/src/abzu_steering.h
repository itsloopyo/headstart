// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/unreal/ue_math.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"

// [[module]] unreal.abzu.steering: ABZU swum through the [first_person] view. The game's keys pitch and turn the
// diver's body, a button swims it the way it points, and the camera trails behind on a yaw and pitch of its own, so
// ControlRotation never turns. Here the mouse (raw input, read from the game window) or the look stick turns the view,
// the body is kept on it, and the movement keys swim ahead, aside and back along it (abzu_swim.h). Where the game moves
// the diver itself (a creature ridden, a tunnel, a flip, a leap out of the water) it is left to, and the view turns with the body.
namespace uht::abzu {

namespace cu = ::cameraunlock::unreal;

inline constexpr const char* kModuleName = "unreal.abzu.steering";

// Finds what it can before there is a diver. Throws when the build lacks a class, field or function it uses.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code);

// Why the first-person view must stay the game's, once the diver's swimming could not be followed; empty until then.
// Game thread.
const std::string& Rejected();

// Game thread, a new frame about to be drawn from the eye: the way the view faces. Back from a gate that held it, the
// same diver faces where it last did, by as far round as the game has turned it since. Nothing, with `why`, for a frame
// the view must stay the game's in: a level that comes in has other pawns, and a diver with no movement yet.
std::optional<cu::FRotator> Facing(std::uintptr_t controller, std::uintptr_t pawn, HWND window, std::string& why);

// Game thread: the way the diver's body points, level across; where the view starts when first person comes on.
cu::FRotator CharacterFacing(std::uintptr_t pawn);

// Game thread, a frame that is not drawn from the eye: the diver is the game's again. `flies` when the
// camera flies out to the game's, and is not cut to it by a gate: it flies back in to the way the diver then faces.
void LetGo(bool flies);

}  // namespace uht::abzu
