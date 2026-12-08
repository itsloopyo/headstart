// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "discover.h"

// The game's own crosshair moved onto where the shot goes. The crosshair is an
// ink widget tree under one of the game's crosshair controllers, which the
// game's scripts make and keep; the controllers are learned as the engine
// calls into their scripts, and each frame the root widget of each is moved
// by its margin to the clean view's aim point as the drawn view sees it.
namespace uht::red::crosshair {

// Hooks the engine's call into a script function. "" when it is in, else why not.
std::string Install(std::uintptr_t base, const discover::Found& found);

// The frame tick, with the reflection up. Main thread only. Throws when a
// call into the game fails.
void Tick();

// Stops the feature: the hook stops taking controllers and every
// root this moved goes back to rest. Main thread. Throws when a call into the
// game fails while putting a root back.
void Off();
// Watches the controllers again after Off, for a retry.
void Resume();

// For the log, since the last: controllers known, frames moved, calls into
// any script, calls into a controller's watched ones, and of those how many
// came on a thread other than the frame tick's.
struct Counts {
    std::uint32_t controllers = 0, moved = 0, calls = 0, seen = 0, offThread = 0;
};
Counts Take();

}  // namespace uht::red::crosshair
