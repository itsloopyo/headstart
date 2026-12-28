// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/unreal/ue_math.h>

namespace uht::lean {

// How far off a wall an eye at a character's head is held, for the near plane it is drawn with: past the plane's corner,
// which at 74 degrees up and down on a 32:9 screen is 3 times as far off as its middle. More for a player who has set
// `upDeg` higher, and never above 5 times, since the body it is swept from may lie close to the floor. `upDeg` and
// `aspect` are 0 where they are not known.
inline double EyeRadiusCm(double nearPlaneCm, double upDeg, double aspect) {
    const double up = std::tan(std::clamp(upDeg, 0.0, 170.0) * std::numbers::pi / 360);
    return std::clamp(std::sqrt(1 + up * up * (1 + aspect * aspect)), 3.0, 5.0) * nearPlaneCm;
}

// How far from a point an eye may be, out of the walls: the lean of a player who stands inside the game, and the eye of
// a character as it is off from the body.
class WallHold {
public:
    // Once a frame. Taken not to be in a wall: `from`.
    ::cameraunlock::unreal::FVector Apply(double nowMs, const ::cameraunlock::unreal::FVector& from, const ::cameraunlock::unreal::FVector& offset,
                                          const ::cameraunlock::camera::LeanClampSettings& settings, ::cameraunlock::camera::LeanQueryFn query, void* context) {
        // As PoseApplier's: a camera cut or a gap brings no walls along.
        constexpr double kCutCm = 100, kCutMs = 250, kMostMs = 100;
        const double gap = nowMs - std::exchange(atMs_, nowMs);
        const auto had = std::exchange(from_, from);
        if (gap > kCutMs || std::hypot(from.X - had.X, from.Y - had.Y, from.Z - had.Z) > kCutCm) clamp_.Reset();
        clamp_.SetSettings(settings);
        const auto allowed = clamp_.Apply({static_cast<float>(from.X), static_cast<float>(from.Y), static_cast<float>(from.Z)},
                                          {static_cast<float>(offset.X), static_cast<float>(offset.Y), static_cast<float>(offset.Z)},
                                          static_cast<float>(std::min(gap, kMostMs) / 1000), query, context);
        return {allowed.x, allowed.y, allowed.z};
    }

private:
    ::cameraunlock::camera::LeanClamp clamp_;
    ::cameraunlock::unreal::FVector from_{};
    double atMs_ = 0;
};

}  // namespace uht::lean
