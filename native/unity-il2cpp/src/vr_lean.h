// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include "unity_math.h"

// How far the walls hold a player who stands inside the game off, in the game's units. The Mono host's
// Pose/LeanStandoff.cs.
namespace uht::unity {

// How far the eyes are from the middle of the head, in metres.
inline constexpr float kEyeAside = 0.036f;
// How much further than a lean the raise stays off what is over it, for a lean that is swept from there not to start against it.
inline constexpr float kRaiseSkinCm = 1;

// How far the furthest corner of what a lens cuts off as too near is from the eye, per unit of near clip.
inline float CornerOf(const Matrix4x4& lens) {
    const float across = (1 + std::fabs(lens.At(0, 2))) / lens.At(0, 0);
    const float up = (1 + std::fabs(lens.At(1, 2))) / lens.At(1, 1);
    return std::sqrt(1 + across * across + up * up);
}

struct Standoff {
    // What the middle of the head keeps clear of it.
    float radius;
    // The furthest near clip that shows nothing of what is behind a wall at that distance, for an eye to its side.
    float nearClip;
};

// `radius` is the profile's, about where a head would touch the wall. It grows only where the near clip cannot come in
// below `least`.
inline Standoff StandoffOf(float radius, float least, float corner, float aside) {
    // A turned head can have a corner nearest to the wall.
    constexpr float kMargin = 1.25f;
    const float held = std::max(radius, least * corner * kMargin + aside);
    return {held, (held - aside) / (corner * kMargin)};
}

}  // namespace uht::unity
