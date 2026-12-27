// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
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

// The engine smooths its frame rate, to no more than 62 a second in Mirror's Edge and Outlast as they are installed. With
// the least and the most it goes by out of reach, it holds no frame back, and the headset sets the pace.
std::vector<std::uintptr_t> SmoothedRates(const Reflection& refl, std::uintptr_t engine);
class QuickPace {
public:
    static constexpr float kNoLimit = 1000;
    // Of an engine that is kept for good. Before the rest, which any thread may call.
    void Of(const std::vector<std::uintptr_t>& rates);
    void Hold();
    void Release();

private:
    struct Rate {
        float* at = nullptr;
        std::optional<float> was;
    };
    std::mutex lock_;
    std::vector<Rate> rates_;
};

}  // namespace uht::ue3
