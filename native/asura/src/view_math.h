// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "view_types.h"

// The Asura view in the neutral frame PoseApplier works in (cm, X forward, Y
// right, Z up) and back. Asura keeps metres in a world whose Y is down, and a
// view's rotation as nine floats stored by rows whose columns are the camera's
// right, down and forward (view_discovery.h). The world is taken into the
// neutral one by (x, y, z) -> (z, x, -y), a reflection, which keeps a right,
// down, forward basis that is right-handed (right x down = forward) a proper
// neutral forward, right, up one. Handed() says whether a view's basis is.
namespace uht::asura::frame {

inline constexpr double kDegPerRadian = 57.29577951308232;

struct Axes {
    double right[3], down[3], forward[3];
};

inline Axes AxesOf(const float rot[9]) {
    Axes a{};
    for (int row = 0; row < 3; ++row) {
        a.right[row] = rot[row * 3 + 0];
        a.down[row] = rot[row * 3 + 1];
        a.forward[row] = rot[row * 3 + 2];
    }
    return a;
}

inline void Store(const Axes& a, float rot[9]) {
    for (int row = 0; row < 3; ++row) {
        rot[row * 3 + 0] = static_cast<float>(a.right[row]);
        rot[row * 3 + 1] = static_cast<float>(a.down[row]);
        rot[row * 3 + 2] = static_cast<float>(a.forward[row]);
    }
}

// right . (down x forward): +1 for a right-handed basis, -1 for a mirrored one.
inline double Handed(const Axes& a) {
    const double* r = a.right;
    const double* d = a.down;
    const double* f = a.forward;
    return r[0] * (d[1] * f[2] - d[2] * f[1]) - r[1] * (d[0] * f[2] - d[2] * f[0]) + r[2] * (d[0] * f[1] - d[1] * f[0]);
}

inline cameraunlock::unreal::FVector ToNeutralDir(const double a[3]) { return {a[2], a[0], -a[1]}; }
inline void FromNeutralDir(const cameraunlock::unreal::FVector& n, double a[3]) {
    a[0] = n.Y;
    a[1] = -n.Z;
    a[2] = n.X;
}

inline Vec3 ToNeutral(const float pos[3]) { return {pos[2] * kCmPerMetre, pos[0] * kCmPerMetre, -pos[1] * kCmPerMetre}; }
inline void FromNeutral(const Vec3& v, float pos[3]) {
    pos[0] = static_cast<float>(v.y / kCmPerMetre);
    pos[1] = static_cast<float>(-v.z / kCmPerMetre);
    pos[2] = static_cast<float>(v.x / kCmPerMetre);
}

inline Rot ToNeutral(const Axes& a) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FVector f = ToNeutralDir(a.forward);
    const cu::FVector d = ToNeutralDir(a.down);
    Rot r;
    r.pitch = std::asin(std::fmax(-1.0, std::fmin(1.0, f.Z))) * kDegPerRadian;
    r.yaw = std::atan2(f.Y, f.X) * kDegPerRadian;
    const cu::FQuat4d level = cu::QuatFromEulerDeg(r.pitch, r.yaw, 0.0);
    const cu::FVector right0 = cu::QuatRotateVec(level, {0, 1, 0});
    const cu::FVector up0 = cu::QuatRotateVec(level, {0, 0, 1});
    const double upR = -(d.X * right0.X + d.Y * right0.Y + d.Z * right0.Z);
    const double upU = -(d.X * up0.X + d.Y * up0.Y + d.Z * up0.Z);
    r.roll = std::atan2(upR, upU) * kDegPerRadian;
    return r;
}

inline Axes FromNeutral(const Rot& r) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FQuat4d q = cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector right = cu::QuatRotateVec(q, {0, 1, 0});
    const cu::FVector up = cu::QuatRotateVec(q, {0, 0, 1});
    Axes a{};
    FromNeutralDir(f, a.forward);
    FromNeutralDir(right, a.right);
    FromNeutralDir({-up.X, -up.Y, -up.Z}, a.down);
    return a;
}

}  // namespace uht::asura::frame
