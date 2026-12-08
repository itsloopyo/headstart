// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include <cameraunlock/math/angle_utils.h>
#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where a beam the game draws on the screen points when it leads the head:
// the clean view's look turned by `multiplier` times the head's turn (clean to
// drawn, the shortest way), seen from the drawn view.
namespace uht::exported::screen_beam {

namespace cu = ::cameraunlock::unreal;

// Past this off the drawn view's centre the beam is held at it: a beam the
// head has turned behind the eye has no place on the screen.
constexpr double kMaxOffDeg = 80.0;

// The tangents of the beam's angle right of and up from the drawn view's
// centre.
struct Tangents {
    double right = 0, up = 0;
};

inline Tangents Lead(const Rot& clean, const Rot& drawn, double multiplier) {
    const cu::FQuat4d qc = cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll);
    const cu::FQuat4d qd = cu::QuatFromEulerDeg(drawn.pitch, drawn.yaw, drawn.roll);
    cu::FQuat4d delta = cu::QuatMul(cu::QuatInv(qc), qd);
    if (delta.W < 0) delta = {-delta.X, -delta.Y, -delta.Z, -delta.W};
    const double half = std::acos(std::clamp(delta.W, -1.0, 1.0));
    const double s = std::sin(half);
    cu::FQuat4d scaled{0, 0, 0, 1};
    if (s > 1e-9) {
        const double h = half * multiplier, k = std::sin(h) / s;
        scaled = {delta.X * k, delta.Y * k, delta.Z * k, std::cos(h)};
    }
    // The beam in the clean view's own axes is the scaled turn's forward; in
    // the drawn view's, that carried back by the whole turn.
    const cu::FVector inDrawn = cu::QuatRotateVec(cu::QuatMul(cu::QuatInv(delta), scaled), {1, 0, 0});
    const double across = std::sqrt(inDrawn.Y * inDrawn.Y + inDrawn.Z * inDrawn.Z);
    if (across < 1e-12) return {};
    const double off = std::min(std::atan2(across, inDrawn.X), kMaxOffDeg * ::cameraunlock::math::kPi / 180.0);
    const double t = std::tan(off) / across;
    return {inDrawn.Y * t, inDrawn.Z * t};
}

}  // namespace uht::exported::screen_beam
