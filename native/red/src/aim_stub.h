// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

// The code a hook in the middle of a routine jumps to, where the shot's
// direction is in an xmm register: it keeps every register a call may change
// and the flags, hands the direction to `peel` spilled to memory, puts it back
// as `peel` left it, and goes on through the trampoline, which runs the
// instructions the hook moved and returns to the routine.
namespace uht::red::aim_stub {

using Peel = void (*)(float* direction) noexcept;

// The stub for the direction in xmm `dir` (0 to 15). Its last eight bytes are
// where the trampoline's address goes once the hook is made. It has no unwind
// info: a stack walk from inside `peel` stops at it, so `peel` must not throw.
std::vector<std::uint8_t> Make(int dir, Peel peel);

// Hooks the instruction at `site` with a stub for xmm `dir`. Throws, naming
// `what`, when the hook cannot be made, and then leaves nothing in place.
void Install(void* site, int dir, Peel peel, const char* what);

}  // namespace uht::red::aim_stub
