// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

#include <cameraunlock/camera/lean_clamp.h>

#include "lean.h"
#include "pose_applier.h"
#include "vr/standing.h"

namespace uht::red::eyes {

namespace cu = ::cameraunlock::unreal;

struct OffWalls {
    cameraunlock::camera::LeanClamp clamp;
    cu::FVector from;
    std::uint64_t ms = 0;
};

// As PoseApplier's lean: a camera cut or a gap brings no walls along.
inline cu::FVector OutOfWalls(OffWalls& hold, double skinCm, const cu::FVector& from, const cu::FVector& lean, const uht::view::LeanQuery& query,
                              bool* cut = nullptr) {
    constexpr double kCutCm = 100;
    constexpr std::uint64_t kCutMs = 250, kMostMs = 100;
    const std::uint64_t now = GetTickCount64(), gap = now - std::exchange(hold.ms, now);
    const cu::FVector had = std::exchange(hold.from, from);
    if (gap > kCutMs || std::hypot(from.X - had.X, from.Y - had.Y, from.Z - had.Z) > kCutCm) {
        hold.clamp.Reset();
        if (cut) *cut = true;
    }
    if (!query.query || !uht::view::CollisionEnabled()) return lean;
    hold.clamp.SetSettings({static_cast<float>(skinCm), uht::view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed =
        hold.clamp.Apply({static_cast<float>(from.X), static_cast<float>(from.Y), static_cast<float>(from.Z)},
                         {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                         static_cast<float>(std::min(gap, kMostMs)) / 1000, query.query, query.context);
    return {allowed.x, allowed.y, allowed.z};
}

// How far over the clean eye the head is, under whatever is straight overhead. Main thread.
class Rise {
public:
    // Before each frame's Next: how high the player's eyes are wanted.
    void Want(double games, bool stands, double players, bool aims, double seconds) {
        want_ = raised_.Next(games, stands, players, aims, seconds);
        by_ = before_ ? std::clamp(seconds - *before_, 0.0, 0.1) : 0;
        before_ = seconds;
    }
    double Wanted() const { return want_; }

    // `way` is up by Wanted, and `query` is lean::RestQuery's. A lintel comes over the eye from one frame to the next. The room that is kept over the eye is
    // more than it needs, so the eye comes down through that at a pace that can be followed, and at once only when it would
    // otherwise be against what is over it.
    cu::FVector Under(const cu::FVector& from, const cu::FVector& way, const uht::view::LeanQuery& query) {
        // The game's near clip was measured at 1.5 to 3.5 cm (cyberpunk-2077-headtracking 2686d08, modules/camera.lua:45).
        constexpr double kClearCm = 5, kDownCmPerS = 180;
        struct Met {
            const uht::view::LeanQuery& query;
            cameraunlock::camera::LeanObstruction what;
        } met{query, {}};
        const uht::view::LeanQuery asks{query.query ? +[](void* c, const cameraunlock::math::Vec3& a, const cameraunlock::math::Vec3& b, float most) {
            Met& m = *static_cast<Met*>(c);
            return m.what = m.query.query(m.query.context, a, b, most);
        } : nullptr, &met};
        bool cut = false;
        const cu::FVector held = OutOfWalls(hold_, headset::kRiseSkinCm, from, way, asks, &cut);
        const double fits = std::hypot(held.X, held.Y, held.Z);
        const double clear = met.what.blocked ? std::max(0.0, lean::RestMetCm() - kClearCm) : std::numeric_limits<double>::infinity();
        up_ = cut || !up_ ? fits : std::max(fits, std::min({want_, *up_ - kDownCmPerS * by_, clear}));
        const double share = want_ > 0 ? *up_ / want_ : 0;
        return {way.X * share, way.Y * share, way.Z * share};
    }

private:
    headset::Raised raised_;
    OffWalls hold_;
    std::optional<double> before_, up_;
    double want_ = 0, by_ = 0;
};

}  // namespace uht::red::eyes
