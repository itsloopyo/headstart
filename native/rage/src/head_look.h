// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "online_guard.h"

// The player's head turned along the drawn view through the profile's [head]
// natives, from inside the script tick (script_tick.h). While the head pose
// turns the drawn view, the head is asked to look at a point along it,
// renewed every 100 ms; once the view is back on the game's camera the look
// is cleared.
namespace uht::rage::head {

struct Natives {
    std::uintptr_t player = 0, look = 0, clear = 0;
    std::int64_t flags = 0, priority = 0;
    // The online guard's natives, read again before each look is asked for:
    // a ped task may be synced to other players, and the guard's own watch
    // only polls every 250 ms.
    online::Guard online;
};

// Runs inside the script tick; only one thread runs it at a time, and a tick
// on another thread meanwhile skips it. firstPerson: the first-person key
// holds the game's first-person camera. The look is not asked for then: that
// camera may hang from the head bone, so a turned head would turn the view a
// second time on top of the pose, and the player does not see their own head
// there.
void Tick(const Natives& natives, bool firstPerson);

}  // namespace uht::rage::head
