// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include <cameraunlock/memory/process_memory.h>
#include "ue_path.h"
#include <cameraunlock/unreal/ue_reflection.h>

// [[module]] unreal.gta_trilogy.steering: the GTA Trilogy Definitive Edition
// on foot, steered through the [first_person] view. The original game under
// Unreal walks the character along its own follow camera, and walking
// sideways swings that camera round, and with it the view and the way the
// keys walk. Here the view keeps a heading of its own, which only the mouse or
// the look stick turn, by as much as the game's own camera turned for them.
// After every frame of the game's, its camera is put back on that heading, so
// the keys walk along the view. How is the profile's [first_person]
// follow_camera:
//
// "trailing" (Vice City, rig runs b5 and b7): the camera trails the character
// on a string and eases its pitch level while he walks. It is put back behind
// him along the view's heading, and the view keeps a pitch of its own too.
// GTA III's code, read in the running game's memory, holds the same patterns;
// the module was not run there.
//
// "turning" (San Andreas, rig runs c7 and c20): the camera keeps a heading
// and a pitch of its own, turns the heading behind the character and moves
// the pitch as he walks. Both are put back. The game's code found here names
// neither field, so each is the one that goes on holding the angle the camera
// is drawn at. San Andreas has no sideways or backwards walk either, so the
// walk is steered too (gta_trilogy_walk.h): the body stays facing the view
// and the keys step him left, right and back.
//
// With [first_person] turn_body_yaw the character's body is drawn facing the
// view as well. In any other camera of the game's (a vehicle, a weapon's own
// view, a cutscene) the view faces as the game's camera does.
namespace uht::gta_trilogy {

namespace cu = ::cameraunlock::unreal;

inline constexpr const char* kModuleName = "unreal.gta_trilogy.steering";

// Finds the game's camera in its code and the functions it calls. Throws when
// the build lacks one or the camera is not found exactly once. `turnBodyYaw`
// is the profile's [first_person] turn_body_yaw, and `turning` its
// follow_camera = "turning".
void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code, bool turning,
             std::optional<double> turnBodyYaw);

// What the game's look stick is read from: the path to the object its
// GetRightStickValues is called on.
const ue::Path& Interface();

struct Frame {
    std::uintptr_t pawn = 0;
    std::uintptr_t gameInterface = 0;  // what Interface() reads; 0 when it reads none
    std::string unread;                // why it reads none
    cu::FRotator game{};               // the way the game's own camera faces this frame
    HWND window = nullptr;
};

// Game thread, a new frame about to be drawn from the eye: the way the view
// faces. The game's own while its camera is not the one that follows the
// character on foot.
cu::FRotator Facing(const Frame& frame);

// Game thread, a frame that is not drawn from the eye: the game's camera is
// its own again. `forget` when first person was switched off; held off by a
// gate, a trailing camera's view comes back with the pitch it had.
void LetGo(bool forget);

}  // namespace uht::gta_trilogy
