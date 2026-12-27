// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "ue3_reflection.h"

namespace uht::ue3 {

// What an Unreal Engine 3 game draws over a view that does not go with eyes inside the scene: motion blur, which smears
// all of it whenever the head turns, and grain, which is another one for each picture and lies in front of the eyes.
// Outlast blurred a turning head's picture until no point of it was to be found again (2026-12-27).

// Where their strengths are for what the player's views are drawn with: floats that are 0 for none. They are in the
// settings the engine worked out for the frame from its world and volumes, and in the effects of the player's chain that
// go by their own.
std::vector<std::uintptr_t> HeadsetEffects(const Reflection& refl, std::uintptr_t player);

// Has those at 0 from when a frame's views are worked out until the renderer has them. The game thread.
class QuietEffects {
public:
    void Hold(const std::vector<std::uintptr_t>& strengths);
    // `strengths` as they are found now: the engine may have let go of one since, and that is not written to.
    void Release(const std::vector<std::uintptr_t>& strengths);
    bool Holds() const { return !held_.empty(); }

private:
    std::vector<std::pair<std::uintptr_t, float>> held_;  // and what each was
};

}  // namespace uht::ue3
