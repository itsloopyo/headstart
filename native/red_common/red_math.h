// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The frame of REDengine 2 and 3 (The Witcher 2 and 3) and the shared one
// (view_types.h). The world is in metres with X right, Y forward and Z up. A
// camera's EulerAngles are degrees kept as roll, pitch, yaw, applied as yaw
// about Z, then pitch, then roll about the view (AxesOf): positive yaw turns
// left, positive pitch looks up and positive roll takes the right side down. Swapping X and Y gives the shared frame with yaw mirrored and
// pitch and roll as they are.
namespace uht::redengine {

constexpr double kDegToRad = kPi / 180.0;

using namespace ::uht::vec;

// As the camera keeps them, degrees.
struct Euler {
    double roll = 0, pitch = 0, yaw = 0;
};

inline Vec3 ToSharedPoint(const V3& red) { return {red.y * kCmPerMetre, red.x * kCmPerMetre, red.z * kCmPerMetre}; }
inline V3 FromSharedPoint(const Vec3& s) { return {s.y / kCmPerMetre, s.x / kCmPerMetre, s.z / kCmPerMetre}; }
// A direction: the same swap, with no scale.
inline Vec3 ToSharedDirection(const V3& red) { return {red.y, red.x, red.z}; }

inline Rot ToSharedRot(const Euler& e) { return {e.pitch, -e.yaw, e.roll}; }
inline Euler FromSharedRot(const Rot& r) { return {r.roll, r.pitch, -r.yaw}; }

struct Axes {
    V3 forward, right, up;
};

// The view's forward, right and up for `e`.
inline Axes AxesOf(const Euler& e) {
    const double sy = std::sin(e.yaw * kDegToRad), cy = std::cos(e.yaw * kDegToRad);
    const double sp = std::sin(e.pitch * kDegToRad), cp = std::cos(e.pitch * kDegToRad);
    const double sr = std::sin(e.roll * kDegToRad), cr = std::cos(e.roll * kDegToRad);
    return {{-sy * cp, cy * cp, sp}, {cy * cr - sy * sp * sr, sy * cr + cy * sp * sr, -cp * sr}, {cy * sr + sy * sp * cr, sy * sr - cy * sp * cr, cp * cr}};
}

// `offset` [right, up, ahead] in metres from `at`, along the level heading of a
// view turned by `yaw` (degrees, as the camera keeps it) with world up.
inline V3 AlongHeading(const V3& at, double yaw, const double (&offset)[3]) {
    const double sy = std::sin(yaw * kDegToRad), cy = std::cos(yaw * kDegToRad);
    const V3 ahead{-sy, cy, 0}, right{cy, sy, 0};
    return {at.x + right.x * offset[0] + ahead.x * offset[2], at.y + right.y * offset[0] + ahead.y * offset[2], at.z + offset[1]};
}

// Whether a camera's fields read as one: a finite position and angles, a FOV
// over 1 and under 179 degrees high, an aspect over 0.1 and under 10 and a
// near plane over 0 and under 100 m.
inline bool ReadsAsCamera(const V3& position, const Euler& angles, double fovY, double aspect, double nearM) {
    const auto within = [](double v, double lo, double hi) { return std::isfinite(v) && v > lo && v < hi; };
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) && std::isfinite(angles.roll) &&
           std::isfinite(angles.pitch) && std::isfinite(angles.yaw) && within(fovY, 1, 179) && within(aspect, 0.1, 10) && within(nearM, 0, 100);
}

}  // namespace uht::redengine

// The Witcher 2's backend and REDengine 3's read the frame as their own.
namespace uht::red2 {
using namespace ::uht::redengine;
}  // namespace uht::red2
namespace uht::red3 {
using namespace ::uht::redengine;
}  // namespace uht::red3
