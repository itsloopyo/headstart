// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where RAGE's camera meets the shared pose code's frame. A render viewport keeps
// its camera as four rows of four floats: right, up, back (the view looks down
// -back) and position in metres, in a right-handed world with Z up (read live in
// RDR2: right x forward = up). The shared frame is centimetres, X forward, Y
// right, Z up and left-handed, so the world's Y is mirrored on the way in and
// out and nothing else changes.
namespace uht::rage {

namespace cu = ::cameraunlock::unreal;

inline constexpr int kMatrixFloats = 16;
inline constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

// A render viewport's 4x4 projection keeps its scale across at [0][0] and up at
// [1][1] (0x14 bytes on): one over the tangent of half the field of view.
inline constexpr std::uint32_t kProjectionScaleUp = 0x14;

inline float ProjectionScale(const std::uint8_t* viewport, std::uint32_t projection, std::uint32_t at) {
    float scale;
    std::memcpy(&scale, viewport + projection + at, sizeof(scale));
    return scale;
}

// The vertical field of view a projection's scale up gives.
inline double VerticalFovDeg(float scaleUp) { return 2.0 * std::atan(1.0 / scaleUp) * kRadToDeg; }

inline cu::FVector ToShared(double x, double y, double z) { return {x, -y, z}; }

struct SharedView {
    Vec3 location;
    Rot rotation;
};

// The rotator whose forward, right and up are the camera's, by the algorithm of
// Unreal's FMatrix::Rotator.
inline SharedView FromMatrix(const float m[kMatrixFloats]) {
    const cu::FVector right = ToShared(m[0], m[1], m[2]);
    const cu::FVector up = ToShared(m[4], m[5], m[6]);
    const cu::FVector fwd = ToShared(-m[8], -m[9], -m[10]);
    Rot r;
    r.pitch = std::atan2(fwd.Z, std::sqrt(fwd.X * fwd.X + fwd.Y * fwd.Y)) * kRadToDeg;
    r.yaw = std::atan2(fwd.Y, fwd.X) * kRadToDeg;
    const cu::FVector levelRight = cu::QuatRotateVec(cu::QuatFromEulerDeg(r.pitch, r.yaw, 0), {0, 1, 0});
    const auto dot = [](const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; };
    r.roll = std::atan2(dot(up, levelRight), dot(right, levelRight)) * kRadToDeg;
    const cu::FVector at = ToShared(m[12], m[13], m[14]);
    return {{at.X * 100.0, at.Y * 100.0, at.Z * 100.0}, r};
}

// Writes `view` over the three axes and the position, leaving each row's
// fourth float as the game had it.
inline void ToMatrix(const SharedView& view, float m[kMatrixFloats]) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.rotation.pitch, view.rotation.yaw, view.rotation.roll);
    const auto row = [&](int r, const cu::FVector& v) {
        const cu::FVector w = ToShared(v.X, v.Y, v.Z);  // the mirror is its own inverse
        m[r * 4 + 0] = static_cast<float>(w.X);
        m[r * 4 + 1] = static_cast<float>(w.Y);
        m[r * 4 + 2] = static_cast<float>(w.Z);
    };
    row(0, cu::QuatRotateVec(q, {0, 1, 0}));
    row(1, cu::QuatRotateVec(q, {0, 0, 1}));
    row(2, cu::QuatRotateVec(q, {-1, 0, 0}));
    row(3, {view.location.x / 100.0, view.location.y / 100.0, view.location.z / 100.0});
}

// The angle in degrees between two cameras' view directions.
inline double TurnDeg(const float a[kMatrixFloats], const float b[kMatrixFloats]) {
    const double dot = a[8] * b[8] + a[9] * b[9] + a[10] * b[10];
    return std::acos(std::fmin(1.0, std::fmax(-1.0, dot))) * kRadToDeg;
}

}  // namespace uht::rage
