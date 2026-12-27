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

// A float that is 0 for none, and the object it is a part of, by which it is known to be there still.
struct Strength {
    std::uintptr_t at = 0;
    std::uintptr_t object = 0, cls = 0;
    std::int32_t index = 0;  // the object's place among the engine's
    bool operator==(const Strength&) const = default;
};

// Those of what the player's views are drawn with. They are in the settings the engine worked out for the frame from its
// world and volumes, and in the effects of the player's chain that go by their own.
std::vector<Strength> HeadsetEffects(const Reflection& refl, std::uintptr_t player);

// Has those at 0 from when a frame's views are worked out until the renderer has them. The game thread.
class QuietEffects {
public:
    void Hold(const std::vector<Strength>& strengths);
    // The game may have ticked since, so what the engine has let go of is not written to.
    void Release(const Reflection& refl);
    bool Holds() const { return !held_.empty(); }

private:
    std::vector<std::pair<Strength, float>> held_;  // and what each was
};

}  // namespace uht::ue3
