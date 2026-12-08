// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "view_types.h"

// Where the engine's camera meets the shared pose code's frame. The compute
// method writes a row-major camera-to-world 4x4 in metres: row 0 the camera's
// right, row 1 its up, row 3 its position, and row 2 the axis it looks away
// from, so the view runs down -row 2. That is what the Assetto Corsa EVO mod's
// signs say, which were settled in the game: against Bugbear's camera, whose
// view runs down +row 2, the same pose maths turns its yaw and pitch and moves
// its forward lean the other way while roll, sideways lean and rise agree,
// which is a mirror along that one axis (tests/kunos_tests.cpp
// PoseMatchesFleetMod). The shared frame is centimetres, X forward, Y right,
// Z up, so the mapping carries that mirror once, here.
namespace uht::kunos {

namespace cu = ::cameraunlock::unreal;

inline constexpr int kTransformFloats = 16;

inline cu::FVector ToShared(double x, double y, double z) { return {-z, x, y}; }

struct SharedView {
    Vec3 location;
    Rot rotation;
};

// The rotator whose forward, right and up are the camera's, by the algorithm of
// Unreal's FMatrix::Rotator.
inline SharedView FromTransform(const float m[kTransformFloats]) {
    constexpr double kDeg = 180.0 / 3.14159265358979323846;
    const cu::FVector right = ToShared(m[0], m[1], m[2]);
    const cu::FVector up = ToShared(m[4], m[5], m[6]);
    const cu::FVector fwd = ToShared(-m[8], -m[9], -m[10]);
    Rot r;
    r.pitch = std::atan2(fwd.Z, std::sqrt(fwd.X * fwd.X + fwd.Y * fwd.Y)) * kDeg;
    r.yaw = std::atan2(fwd.Y, fwd.X) * kDeg;
    const cu::FVector levelRight = cu::QuatRotateVec(cu::QuatFromEulerDeg(r.pitch, r.yaw, 0), {0, 1, 0});
    const auto dot = [](const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; };
    r.roll = std::atan2(dot(up, levelRight), dot(right, levelRight)) * kDeg;
    const cu::FVector at = ToShared(m[12], m[13], m[14]);
    return {{at.X * kCmPerMetre, at.Y * kCmPerMetre, at.Z * kCmPerMetre}, r};
}

// Writes `view` back over the basis and position, leaving the homogeneous
// column as the engine had it.
inline void ToTransform(const SharedView& view, float m[kTransformFloats]) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.rotation.pitch, view.rotation.yaw, view.rotation.roll);
    // The inverse of ToShared: engine (x, y, z) = (Y, Z, -X), times `sign`.
    const auto row = [&](int r, const cu::FVector& v, double sign) {
        m[r * 4 + 0] = static_cast<float>(sign * v.Y);
        m[r * 4 + 1] = static_cast<float>(sign * v.Z);
        m[r * 4 + 2] = static_cast<float>(sign * -v.X);
    };
    row(0, cu::QuatRotateVec(q, {0, 1, 0}), 1);
    row(1, cu::QuatRotateVec(q, {0, 0, 1}), 1);
    row(2, cu::QuatRotateVec(q, {1, 0, 0}), -1);
    row(3, {view.location.x / kCmPerMetre, view.location.y / kCmPerMetre, view.location.z / kCmPerMetre}, 1);
}

}  // namespace uht::kunos
