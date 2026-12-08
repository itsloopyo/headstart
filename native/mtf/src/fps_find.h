// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "dti.h"
#include "image.h"

// What the first-person controls need found in the game, with no hook in it.
namespace uht::mtf::fps {

// The play camera's move: the virtual of the camera class, one it overrides
// rather than takes from its parent, that puts the camera's eye (uCamera's
// mCameraPos, at `eye`). The controls put the camera at the player's eye
// right after it, so nothing the game does with the eye that frame sees the
// game's own.
//
// One slot whose own code stores to this->eye, where no slot calls a function
// that stores it, is the move. Resident Evil 6's uCameraCtrl has one, slot 21
// (BH6.exe 0x60D380, `fstp dword [esi+0x50]` with esi = this, read
// 2026-11-24); slot 9, which moves the camera and copies the eye on for the
// aim, stores none. Where no slot stores it itself, the one slot that calls a
// function with ECX = this that stores it is the move: Resident Evil 5's
// uCameraCtrl slot 7 (re5dx9.exe 0x841C50, `mov ecx, esi; call 0x840650`,
// which stores [edi+0x50] with edi = this; read 2026-11-24). Anything else
// finds none. The function a slot calls is read one call deep: a storer
// reached through a second call or a jmp thunk is not seen.
//
// A function is read in address order to the first ret or jmp past every
// forward branch before it, the int3 padding, or kMoveSpan bytes. The class's
// vtable ends at the next class's vtable in the registry, or at the first
// entry that is not code, at most kMostSlots entries.
inline constexpr std::uintptr_t kMoveSpan = 0x4000;
inline constexpr int kMostSlots = 64;
struct Move {
    int slot = -1;
    std::uintptr_t function = 0;
    // The function that stores the eye: `function` itself, or the one it calls.
    std::uintptr_t storer = 0;
};
// Nothing, with `why` saying what was looked for, when no slot or more than
// one is found, or the class's vtables disagree.
std::optional<Move> FindMove(const image::Image& img, const dti::Registry& reg, const dti::Class& camera, std::uint32_t eye, std::string& why);

}  // namespace uht::mtf::fps
