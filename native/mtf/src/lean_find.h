// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <set>

#include "image.h"

// What the lean's wall check needs found in the game, with no hook in it.
namespace uht::mtf::lean {

// The camera's own wall check: the collision system's call that moves a point
// toward where a sphere is let go until the sphere fits, which the play camera
// makes to pull its eye in from a wall and then stores where it stopped: the
// collision system's static pointer loaded into ecx, the call, its result
// tested, and a float off the stack stored at the camera's eye
// (Resident Evil 5's uCameraCtrl, re5dx9.exe, read 2026-11-06). The check is a
// thiscall on the collision system with four arguments, which it pops
// (ret 0x10): the point wanted, moved to where the sphere stops; the point the
// sphere starts from; the sphere, an offset and a radius; and the filter
// (what it collides with, and the sCollision::Node it gathers into).
struct WallCheck {
    std::uintptr_t check = 0;
    // Where the static pointer to the collision system is.
    std::uintptr_t system = 0;
    // Where each such call returns to.
    std::set<std::uintptr_t> returns;
};
// `eye` is uCamera's mCameraPos offset. Throws when no code makes such a call,
// two calls name different checks or pointers, or the check does not pop
// four arguments.
WallCheck FindWallCheck(const image::Image& img, std::uint32_t eye);

// The slot of a class's DTI's vtable that makes an object of it
// (newInstance, a thiscall on the DTI): the one function among its first
// kDtiSlots that pushes the class's `size` as an immediate for the next call,
// the allocation, before it returns or jumps (re5dx9.exe sCollision::Node's
// DTI, slot 1 0x4AAD10, read 2026-11-25: `push 10h; push 70h; call edx`, the
// node 0x70 bytes; BH6.exe slot 1 0x10BD1A0 the same with 0A0h). Throws when
// no slot or several do.
inline constexpr int kDtiSlots = 4;
int FindNewInstanceSlot(const image::Image& img, std::uintptr_t dtiVtable, std::uint32_t size);

// The slot of an object's vtable that destroys it and, when bit 0 of its one
// argument is set, frees it (MSVC's deleting destructor, a thiscall that pops
// that argument): the one function among the first kObjectSlots that tests
// bit 0 of its first stack argument, addressed off esp, and returns with
// `ret 4` before any jump out (re5dx9.exe sCollision::Node, slot 0 0x4AADE0,
// read 2026-11-25: `test byte ptr [esp+0Ch], 1` after two pushes; BH6.exe
// slot 0 0x10BD200). The esp is followed through pushes, pops and add or sub
// esp only, so a frame built another way reads as no destructor. Throws when
// no slot or several do.
inline constexpr int kObjectSlots = 4;
int FindDeletingDestructorSlot(const image::Image& img, std::uintptr_t vtable);

}  // namespace uht::mtf::lean
