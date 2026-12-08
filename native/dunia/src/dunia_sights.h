// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "dunia_sights_discovery.h"

// The sights read where the eye's offset is picked (dunia_sights_discovery.h),
// in the 64-bit builds whose camera update is not read (Far Cry 4, Primal).
namespace uht::duniasights {

#if defined(_WIN64)
// With `breakpoint` (a module that takes no inline hooks, Far Cry 4), an
// execute breakpoint on the test reads the byte from the block in rax there.
// Otherwise the pick's function is detoured, and after it runs the pawn is
// asked for as the function asks and the byte read from its block. Throws
// when the breakpoint or the detour cannot be put in.
void Install(const dunia::sights::Pick& pick, bool breakpoint);

// Whether the sights were up when the eye's offset was last picked; false
// when it has not been picked lately (a menu, a load, and with the
// breakpoint, no weapon in hand, the test running only with one).
bool SightsUp();
#endif

}  // namespace uht::duniasights
