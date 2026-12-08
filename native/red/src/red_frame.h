// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// REDengine's camera to and from the shared frame (view_types.h: centimetres,
// X forward, Y right, Z up). REDengine keeps metres with X right, Y forward and
// Z up, right-handed, and a camera's orientation as a quaternion (i, j, k, r)
// turning those local axes into the world's. Swapping X and Y takes one frame
// to the other; on a rotation that keeps the axis swapped and turns the angle
// round, so the quaternion's vector part is swapped and negated.
namespace uht::red::frame {

namespace cu = ::cameraunlock::unreal;

// A world position: REDengine's three fixed-point int32 axes, 1/131072 m each.
inline constexpr double kFixedPerMetre = 131072.0;

inline Vec3 FromRed(const double m[3]) { return {m[1] * 100.0, m[0] * 100.0, m[2] * 100.0}; }
inline void ToRed(const Vec3& v, double m[3]) {
    m[0] = v.y / 100.0;
    m[1] = v.x / 100.0;
    m[2] = v.z / 100.0;
}

inline cu::FQuat4d QuatFromRed(const float q[4]) { return {-q[1], -q[0], -q[2], q[3]}; }
inline void QuatToRed(const cu::FQuat4d& u, float q[4]) {
    q[0] = static_cast<float>(-u.Y);
    q[1] = static_cast<float>(-u.X);
    q[2] = static_cast<float>(-u.Z);
    q[3] = static_cast<float>(u.W);
}

inline Rot RotFromRed(const float q[4]) {
    const cu::FRotator r = cu::QuatToRotator(QuatFromRed(q));
    return {r.Pitch, r.Yaw, r.Roll};
}
inline void RotToRed(const Rot& r, float q[4]) { QuatToRed(cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll), q); }

// A REDengine quaternion turning a REDengine vector.
inline void Turn(const float q[4], const float v[3], float out[3]) {
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    const double tx = 2.0 * (y * v[2] - z * v[1]);
    const double ty = 2.0 * (z * v[0] - x * v[2]);
    const double tz = 2.0 * (x * v[1] - y * v[0]);
    out[0] = static_cast<float>(v[0] + w * tx + (y * tz - z * ty));
    out[1] = static_cast<float>(v[1] + w * ty + (z * tx - x * tz));
    out[2] = static_cast<float>(v[2] + w * tz + (x * ty - y * tx));
}

// The camera's forward, REDengine's local +Y, in the world.
inline void Forward(const float q[4], float out[3]) {
    const float y[3] = {0, 1, 0};
    Turn(q, y, out);
}

}  // namespace uht::red::frame
