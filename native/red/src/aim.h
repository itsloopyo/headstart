// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "discover.h"

// The shot on the clean view. A round's direction is made in two places: the
// weapon fire routine normalises (target - muzzle), and each hitscan round's
// physical ray normalises its own. Both are hooked just after the normalise,
// where a check compares the direction with the frame's clean and drawn views
// (view::LastView); a round that follows the drawn view, which only the head
// pose could have put there, is turned back by the turn from the drawn view to
// the clean one. A round that already follows the clean view, or neither (an
// NPC's), is left as it is.
namespace uht::red::aim {

// Hooks the two, or neither: rounds put on the clean view at one of the two places alone
// would land in two places. Returns why neither is in, empty when both are. With them out
// the rounds follow the drawn view, to where the game draws its crosshair.
std::string Install(std::uintptr_t base, const discover::Found& found);

// Counts since the last call, for the log: rounds checked, turned back, and
// left on the clean view.
struct Counts {
    std::uint32_t checked = 0, turned = 0, clean = 0;
};
Counts Take();

}  // namespace uht::red::aim
