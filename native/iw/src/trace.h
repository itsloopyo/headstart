// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "iw_math.h"

// A line traced through the game's world with the game's own trace
// (discover.h Trace), skipping the player's entity. Game thread.
namespace uht::iw::trace {

struct Hit {
    // How far along the line it stopped, 0 to 1; 1 is nothing hit.
    double fraction = 1;
    V3 normal;
};

// What a bullet from `start` to `end` would hit, characters included.
Hit Line(const found::Trace& trace, const V3& start, const V3& end);

}  // namespace uht::iw::trace
