// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/hooks/hw_breakpoint.h>

// The camera commit sits inside a function, after a jump and with nothing
// calling it, so there is nothing an inline hook could attach to
// (no-mans-sky-headtracking src/camera/commit_hook.cpp, which traps the same
// instruction the same way). The commits, the torch and the cull camera are
// reached by core's execute breakpoints instead.
namespace uht::nms::breakpoint {

struct Trap {
    std::uintptr_t at;
    ::cameraunlock::hooks::hw_breakpoint::Handler handler;
};

// Trap i takes core's slot kSlot[i]: debug registers 2 and 3 first, then 1
// and 0, which a debugger hands out first.
constexpr int kSlot[] = {1, 0, 3, 2};

}  // namespace uht::nms::breakpoint
