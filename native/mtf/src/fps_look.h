// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "game_math.h"
#include "mtf_math.h"

// The arithmetic of [first_person.controls] (fps_controls.h), apart from the
// game so the tests can hold it.
namespace uht::mtf::fps {

// How far up or down the view looks: short of straight up or down, so the
// camera put on keeps a heading the game can walk along.
inline constexpr double kPitchLimitDeg = 85.0;
// The body is turned to the view only while it moves slower than this over
// the ground, and no faster than kBodyDegPerSecond.
inline constexpr double kStandingCmPerSecond = 30.0;
inline constexpr double kBodyDegPerSecond = 720.0;

// The pitch the view looks at, in degrees up: the game's `value` times the
// degrees a unit of it stands for, held within kPitchLimitDeg.
inline double PitchDeg(double value, double degPerUnit) {
    return std::clamp(value * degPerUnit, -kPitchLimitDeg, kPitchLimitDeg);
}

// The game's yaw (radians, atan2(x, z)) and the view's pitch (degrees, held
// within kPitchLimitDeg) looking from `from` to `at`; false when they are too
// close together to give a direction.
inline bool Toward(const V3& from, const V3& at, double& yawRad, double& pitchDeg) {
    const V3 d = at - from;
    const double level = std::sqrt(d.x * d.x + d.z * d.z);
    if (!(Length(d) > 1e-3)) return false;
    yawRad = std::atan2(d.x, d.z);
    pitchDeg = std::clamp(std::atan2(d.y, level) * 180.0 / kPi, -kPitchLimitDeg, kPitchLimitDeg);
    return true;
}

// The game's world direction for a yaw (radians, atan2(x, z)) and a pitch
// (degrees, up positive). The game's Y is up.
inline V3 Forward(double yawRad, double pitchDeg) {
    const double p = pitchDeg * kPi / 180.0;
    return {std::sin(yawRad) * std::cos(p), std::sin(p), std::cos(yawRad) * std::cos(p)};
}

// The same view as a rotation in the shared frame.
inline Rot ViewRotation(double yawRad, double pitchDeg) {
    const V3 f = Forward(yawRad, pitchDeg);
    Vec3 unused{};
    Rot r{};
    ToShared(AxesOf(V3{}, f, V3{0, 1, 0}), V3{}, unused, r);
    return r;
}

// The eye in the shared frame: the joint at `joint` (the game's frame) moved
// [right, up, ahead] metres along the view's level heading `yawDeg` (shared).
inline Vec3 EyeAt(const V3& joint, double yawDeg, const std::array<double, 3>& offsetM) {
    const cu::FVector at = ToSharedDir(joint);
    const double yaw = yawDeg * kPi / 180.0;
    const double right = offsetM[0] * 100, up = offsetM[1] * 100, ahead = offsetM[2] * 100;
    return {at.X + std::cos(yaw) * ahead - std::sin(yaw) * right, at.Y + std::sin(yaw) * ahead + std::cos(yaw) * right, at.Z + up};
}

// The camera put on: at `eye` (the game's frame) looking along the game's
// yaw and pitch, its target `dist` ahead, with no roll.
struct Placed {
    V3 eye, target, up;
};
inline Placed Place(const V3& eye, double yawRad, double pitchDeg, double dist) {
    const V3 f = Forward(yawRad, pitchDeg);
    const Axes a = AxesOf(eye, eye + f, V3{0, 1, 0});
    return {eye, eye + f * dist, a.up};
}

// The yaw (radians, atan2(x, z)) a uCoord.mQuat turns the model's forward to.
inline double FacingOf(const std::array<float, 4>& q) {
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    return std::atan2(2 * (x * z + w * y), 1 - 2 * (x * x + y * y));
}

// The quaternion `q` (x, y, z, w) turned `yawRad` more about the world's +Y,
// keeping any lean the game gave it.
inline std::array<float, 4> Turned(const std::array<float, 4>& q, double yawRad) {
    const double s = std::sin(yawRad / 2), c = std::cos(yawRad / 2);
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    return {static_cast<float>(c * x + s * z), static_cast<float>(c * y + s * w), static_cast<float>(c * z - s * x),
            static_cast<float>(c * w - s * y)};
}

// The body's yaw this frame: toward `viewYaw` from `bodyYaw` (radians), by
// no more than kBodyDegPerSecond over `seconds`.
inline double TurnToward(double bodyYaw, double viewYaw, double seconds) {
    const double left = std::remainder(viewYaw - bodyYaw, 2 * kPi);
    const double most = kBodyDegPerSecond * kPi / 180.0 * seconds;
    return bodyYaw + std::clamp(left, -most, most);
}

}  // namespace uht::mtf::fps
