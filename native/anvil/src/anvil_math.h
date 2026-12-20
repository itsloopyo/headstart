// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of an AnvilNext camera, with no game in it.
//
// The game publishes a camera as a position in metres and a quaternion
// (x, y, z, w) in a right-handed world with Z up. The camera's own axes are X
// right, Y forward and Z up: a turn about +Z by a positive angle turns the
// view left, and one about +X tips it up (assassins-creed-unity-headtracking
// src/hooks/camera_hook.cpp:174-205,1049-1082, where the signs were settled in
// the game, and .lab/NOTES.md "v3 result", which read right, forward and up
// off the render view's rows).
// The shared frame (view_types.h: X forward, Y right, Z up, centimetres) is
// that world with X and Y swapped: shared = (y, x, z).
namespace uht::anvil {

constexpr double kDeg = kPi / 180.0;

using namespace ::uht::vec;

struct Quat {
    double x = 0, y = 0, z = 0, w = 1;
};

struct View {
    V3 right, forward, up, eye;
};

inline V3 ToShared(const V3& g) { return {g.y, g.x, g.z}; }
inline V3 FromShared(const V3& s) { return {s.y, s.x, s.z}; }

inline V3 Rotate(const Quat& q, const V3& v) {
    const V3 u{q.x, q.y, q.z};
    const V3 t = Scale(Cross(u, v), 2.0);
    return v + Scale(t, q.w) + Cross(u, t);
}

// The view a published position and rotation hold, or nothing when the
// rotation is not a unit quaternion or either is not finite: then they are not
// a camera's.
inline std::optional<View> ReadView(const float position[4], const float rotation[4]) {
    const Quat q{rotation[0], rotation[1], rotation[2], rotation[3]};
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!std::isfinite(n) || std::fabs(n - 1.0) > 0.01) return std::nullopt;
    View v;
    v.eye = {position[0], position[1], position[2]};
    if (!Finite(v.eye)) return std::nullopt;
    const Quat unit{q.x / n, q.y / n, q.z / n, q.w / n};
    v.right = Rotate(unit, {1, 0, 0});
    v.forward = Rotate(unit, {0, 1, 0});
    v.up = Rotate(unit, {0, 0, 1});
    return v;
}

// The quaternion whose axes are the view's, with w not negative.
inline Quat ToQuat(const View& v) {
    // The rotation matrix's columns are right, forward and up.
    const double m00 = v.right.x, m10 = v.right.y, m20 = v.right.z;
    const double m01 = v.forward.x, m11 = v.forward.y, m21 = v.forward.z;
    const double m02 = v.up.x, m12 = v.up.y, m22 = v.up.z;
    Quat q;
    const double trace = m00 + m11 + m22;
    if (trace > 0) {
        const double s = std::sqrt(trace + 1.0) * 2.0;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25 * s};
    } else if (m00 > m11 && m00 > m22) {
        const double s = std::sqrt(1.0 + m00 - m11 - m22) * 2.0;
        q = {0.25 * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        const double s = std::sqrt(1.0 + m11 - m00 - m22) * 2.0;
        q = {(m01 + m10) / s, 0.25 * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        const double s = std::sqrt(1.0 + m22 - m00 - m11) * 2.0;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25 * s, (m10 - m01) / s};
    }
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w) * (q.w < 0 ? -1.0 : 1.0);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

// Writes the view's eye and rotation as the game publishes them. The
// position's fourth float is left as the game had it. The quaternion is
// written on the side of `like` (q and -q are one rotation), so a consumer
// that blends this frame's with the last does not swing the long way round.
inline void WriteView(const View& v, const float like[4], float position[4], float rotation[4]) {
    position[0] = static_cast<float>(v.eye.x);
    position[1] = static_cast<float>(v.eye.y);
    position[2] = static_cast<float>(v.eye.z);
    Quat q = ToQuat(v);
    if (q.x * like[0] + q.y * like[1] + q.z * like[2] + q.w * like[3] < 0) q = {-q.x, -q.y, -q.z, -q.w};
    rotation[0] = static_cast<float>(q.x);
    rotation[1] = static_cast<float>(q.y);
    rotation[2] = static_cast<float>(q.z);
    rotation[3] = static_cast<float>(q.w);
}

// The view as the shared frame's eye (cm) and rotation.
inline void ToShared(const View& v, Vec3& eye, Rot& rot) {
    const V3 f = ToShared(v.forward), r = ToShared(v.right), u = ToShared(v.up);
    const ::cameraunlock::unreal::FRotator turned =
        ::cameraunlock::unreal::RotatorFromAxes({f.x, f.y, f.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z});
    rot = {turned.Pitch, turned.Yaw, turned.Roll};
    const V3 p = Scale(ToShared(v.eye), kCmPerMetre);
    eye = {p.x, p.y, p.z};
}

// The view at the shared frame's eye and rotation.
inline View FromShared(const Vec3& eye, const Rot& rot) {
    ::cameraunlock::unreal::FVector forward, right, up;
    ::cameraunlock::unreal::AxesFromRotator({rot.pitch, rot.yaw, rot.roll}, forward, right, up);
    const V3 f{forward.X, forward.Y, forward.Z}, r{right.X, right.Y, right.Z}, u{up.X, up.Y, up.Z};
    View v;
    v.right = FromShared(r);
    v.forward = FromShared(f);
    v.up = FromShared(u);
    v.eye = FromShared(Scale({eye.x, eye.y, eye.z}, 1.0 / kCmPerMetre));
    return v;
}

}  // namespace uht::anvil
