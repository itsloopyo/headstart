// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// CryEngine's camera matrix to and from the shared view frame (view_types.h).
//
// A CCamera opens with a Matrix34: row-major float[3][4] whose columns are the
// camera's right, forward and up axes and its position, in metres, in a
// right-handed world with Z up (kingdom-come-deliverance-headtracking
// src/cryengine_types.h:8-41, and the same in prey-headtracking). Swapping
// X and Y takes a Cry vector to that frame, so the head turns and leans the
// fleet's Cry mods settled in game (yaw and roll negated, lean along
// (-x, -z, y) in the clean basis) are what the shared maths already does.
namespace uht::cry::frame {

namespace cu = ::cameraunlock::unreal;

inline cu::FVector Swap(double x, double y, double z) { return {y, x, z}; }

inline void FromMatrix(const float m[12], Vec3& location, Rot& rotation) {
    const cu::FVector right = Swap(m[0], m[4], m[8]);
    const cu::FVector fwd = Swap(m[1], m[5], m[9]);
    const cu::FVector up = Swap(m[2], m[6], m[10]);
    const cu::FVector t = Swap(m[3] * 100.0, m[7] * 100.0, m[11] * 100.0);
    location = {t.X, t.Y, t.Z};
    // The rotation whose columns are forward, right and up, as a quaternion.
    const double r00 = fwd.X, r01 = right.X, r02 = up.X;
    const double r10 = fwd.Y, r11 = right.Y, r12 = up.Y;
    const double r20 = fwd.Z, r21 = right.Z, r22 = up.Z;
    cu::FQuat4d q{};
    const double trace = r00 + r11 + r22;
    if (trace > 0) {
        const double s = std::sqrt(trace + 1.0) * 2.0;
        q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25 * s};
    } else if (r00 > r11 && r00 > r22) {
        const double s = std::sqrt(1.0 + r00 - r11 - r22) * 2.0;
        q = {0.25 * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
    } else if (r11 > r22) {
        const double s = std::sqrt(1.0 + r11 - r00 - r22) * 2.0;
        q = {(r01 + r10) / s, 0.25 * s, (r12 + r21) / s, (r02 - r20) / s};
    } else {
        const double s = std::sqrt(1.0 + r22 - r00 - r11) * 2.0;
        q = {(r02 + r20) / s, (r12 + r21) / s, 0.25 * s, (r10 - r01) / s};
    }
    const double n = std::sqrt(q.X * q.X + q.Y * q.Y + q.Z * q.Z + q.W * q.W);
    const cu::FRotator r = cu::QuatToRotator({q.X / n, q.Y / n, q.Z / n, q.W / n});
    rotation = {r.Pitch, r.Yaw, r.Roll};
}

inline void ToMatrix(const Vec3& location, const Rot& rotation, float m[12]) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    const cu::FVector fwd = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector right = cu::QuatRotateVec(q, {0, 1, 0});
    const cu::FVector up = cu::QuatRotateVec(q, {0, 0, 1});
    // Swap is its own inverse.
    const cu::FVector r = Swap(right.X, right.Y, right.Z);
    const cu::FVector f = Swap(fwd.X, fwd.Y, fwd.Z);
    const cu::FVector u = Swap(up.X, up.Y, up.Z);
    const cu::FVector t = Swap(location.x / 100.0, location.y / 100.0, location.z / 100.0);
    const double rows[3][4] = {{r.X, f.X, u.X, t.X}, {r.Y, f.Y, u.Y, t.Y}, {r.Z, f.Z, u.Z, t.Z}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) m[i * 4 + j] = static_cast<float>(rows[i][j]);
}

}  // namespace uht::cry::frame
