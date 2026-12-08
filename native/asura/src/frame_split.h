// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "code.h"

// Where a frame stops updating the game and starts drawing it, found from the
// game's own call stacks rather than named per game. The view is published
// from the update (the camera's rotation set through the view's setter) and
// the frame is presented from the render, both on the one thread that runs
// the frame. Read from the outermost call in, the two stacks share the main
// loop and the frame function; the first return address they disagree on is
// where they part:
//   - Both in one function (the frame function, called the update, then the
//     render): the update and the render are the functions the next return
//     address in on each side lies in.
//   - In two functions: the update ended by jumping into the render (Sniper
//     Elite V2 Remastered's update tail-jumps to it), and those are the two.
// The pose goes into the view as the render starts and comes out as the next
// update does, so everything the game updates reads the view it published.
namespace uht::asura::split {

// One stack slot holding a return address into the game's code: an address
// that a call instruction ends on.
struct Slot {
    std::uintptr_t at = 0;  // where on the stack
    Va ret = 0;
};

// The slots in [lo, hi) (a stack, or a copy of one with `stackBase` the
// address its first word had) holding return addresses into `image`, the
// innermost (lowest) first.
std::vector<Slot> ReturnSlots(const Image& image, const std::uintptr_t* lo, const std::uintptr_t* hi, std::uintptr_t stackBase);

// Whether the code ending at `ret` is a call: E8 rel32, or FF /2.
bool AfterCall(const Image& image, Va ret);

struct Split {
    Va update = 0;
    Va render = 0;
};

// The update and the render from the stack at the view's publish and the
// stack at Present, both from ReturnSlots on the same thread. Throws when the
// stacks share nothing, never part, or part in a way neither case above reads.
Split Find(const Image& image, const std::vector<Slot>& publish, const std::vector<Slot>& present);

}  // namespace uht::asura::split
