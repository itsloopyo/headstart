// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include "zoe.h"

// Where a first-person player looks, kept apart from where the character
// faces. The game turns a character to face the way it walks, and walks it
// relative to the camera, so a view that followed the facing would turn the
// walk with it each frame and spin the character.
namespace uht::obscure::look {

// Full right-stick deflection turns the view this fast.
constexpr double kTurnDegPerSec = 150.0;
// A count of the mouse turns the view this far.
constexpr double kMouseDegPerCount = 0.12;
constexpr double kPitchLimitDeg = 75.0;

struct Look {
    double yaw = 0;    // radians about world Z from +X, counterclockwise from above (a left turn)
    double pitch = 0;  // radians, positive up
};

inline constexpr double kRadPerDeg = 3.14159265358979323846 / 180.0;

// A look along `forward`'s direction on the ground, level.
inline Look Along(const V3& forward) { return {std::atan2(forward.y, forward.x), 0}; }

// `x` right and `y` up, each -1..1, held for `seconds`.
inline Look Turn(Look l, double x, double y, double seconds) {
    l.yaw -= x * kTurnDegPerSec * kRadPerDeg * seconds;
    l.pitch = std::clamp(l.pitch + y * kTurnDegPerSec * kRadPerDeg * seconds, -kPitchLimitDeg * kRadPerDeg,
                         kPitchLimitDeg * kRadPerDeg);
    return l;
}

// Mouse counts `x` right and `y` down.
inline Look TurnByMouse(Look l, double x, double y) {
    l.yaw -= x * kMouseDegPerCount * kRadPerDeg;
    l.pitch = std::clamp(l.pitch - y * kMouseDegPerCount * kRadPerDeg, -kPitchLimitDeg * kRadPerDeg, kPitchLimitDeg * kRadPerDeg);
    return l;
}

// How far `l`'s yaw is turned from `facing` on the ground, radians, -pi..pi,
// counterclockwise from above.
inline double YawFrom(const V3& facing, const Look& l) {
    return std::remainder(l.yaw - std::atan2(facing.y, facing.x), 2 * 3.14159265358979323846);
}

// `p` turned `by` radians counterclockwise from above about the vertical through `pivot`.
inline V3 TurnAboutUp(const V3& p, const V3& pivot, double by) {
    const double c = std::cos(by), s = std::sin(by), x = p.x - pivot.x, y = p.y - pivot.y;
    return {pivot.x + x * c - y * s, pivot.y + x * s + y * c, p.z};
}

// The unit direction `l` looks along, in the game's world.
inline V3 Forward(const Look& l) {
    return {std::cos(l.pitch) * std::cos(l.yaw), std::cos(l.pitch) * std::sin(l.yaw), std::sin(l.pitch)};
}

// A camera at `eye` looking `l`'s way, built as the game's LookAt builds one:
// right = forward x world up, up = right x forward.
inline CameraAxes At(const V3& eye, const Look& l) {
    const double cy = std::cos(l.yaw), sy = std::sin(l.yaw), cp = std::cos(l.pitch), sp = std::sin(l.pitch);
    CameraAxes c;
    c.eye = eye;
    c.forward = Forward(l);
    c.right = {sy, -cy, 0};
    c.up = {-sp * cy, -sp * sy, cp};
    return c;
}

}  // namespace uht::obscure::look
