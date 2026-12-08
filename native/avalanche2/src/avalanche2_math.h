// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// Just Cause 2's frame and the shared one (view_types.h). The world is in
// metres, Y up. A camera's transform is four rows of four floats: right, up,
// back (the camera looks along the third row's negative) and the position,
// the fourth column 0, 0, 0, 1. The world is right-handed (right x up =
// back): rig run r5 of 2026-11-12 turned the view left for a head turned
// right and down for a head raised, and rolled it the right way, while the
// third row was taken for forward. Taking (x, y, z) to the shared (-z, x, y)
// mirrors it into the shared left-handed frame.
namespace uht::avalanche2 {

constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

using namespace ::uht::vec;

inline Vec3 ToSharedPoint(const V3& g) { return {-g.z * kCmPerMetre, g.x * kCmPerMetre, g.y * kCmPerMetre}; }
inline V3 FromSharedPoint(const Vec3& s) { return {s.y / kCmPerMetre, s.z / kCmPerMetre, -s.x / kCmPerMetre}; }
inline Vec3 ToSharedDirection(const V3& g) { return {-g.z, g.x, g.y}; }
inline V3 FromSharedDirection(const Vec3& s) { return {s.y, s.z, -s.x}; }

// A camera transform, with the way it looks in place of the game's back row.
struct Transform {
    V3 right, up, forward, position;
};

inline Transform FromRows(const float (&m)[16]) {
    return {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {-m[8], -m[9], -m[10]}, {m[12], m[13], m[14]}};
}

inline void ToRows(const Transform& t, float (&m)[16]) {
    const V3 back = Scale(t.forward, -1);
    const V3* rows[4] = {&t.right, &t.up, &back, &t.position};
    for (int i = 0; i < 4; ++i) {
        m[4 * i + 0] = static_cast<float>(rows[i]->x);
        m[4 * i + 1] = static_cast<float>(rows[i]->y);
        m[4 * i + 2] = static_cast<float>(rows[i]->z);
        m[4 * i + 3] = i == 3 ? 1.0f : 0.0f;
    }
}

// Unit axes at right angles in the game's handedness: a camera this code can
// turn and give back without changing what it does not mean to.
// Cross(right, up) = back in the game's world.
inline bool Orthonormal(const Transform& t) {
    if (!Finite(t.right) || !Finite(t.up) || !Finite(t.forward) || !Finite(t.position)) return false;
    const auto unit = [](const V3& v) { return std::fabs(Length(v) - 1) < 1e-3; };
    if (!unit(t.right) || !unit(t.up) || !unit(t.forward)) return false;
    if (std::fabs(Dot(t.right, t.up)) > 1e-3 || std::fabs(Dot(t.up, t.forward)) > 1e-3 || std::fabs(Dot(t.forward, t.right)) > 1e-3)
        return false;
    return Dot(Cross(t.right, t.up), t.forward) < -0.99;
}

namespace cu = ::cameraunlock::unreal;

// The camera's view in the shared frame: its position in cm and its rotation.
inline void ToShared(const Transform& t, Vec3& location, Rot& rotation) {
    const Vec3 f = ToSharedDirection(t.forward), r = ToSharedDirection(t.right), u = ToSharedDirection(t.up);
    location = ToSharedPoint(t.position);
    // The rotation whose columns are forward, right and up, as a quaternion.
    const double r00 = f.x, r01 = r.x, r02 = u.x;
    const double r10 = f.y, r11 = r.y, r12 = u.y;
    const double r20 = f.z, r21 = r.z, r22 = u.z;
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
    const cu::FRotator rot = cu::QuatToRotator({q.X / n, q.Y / n, q.Z / n, q.W / n});
    rotation = {rot.Pitch, rot.Yaw, rot.Roll};
}

inline Transform FromShared(const Vec3& location, const Rot& rotation) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector r = cu::QuatRotateVec(q, {0, 1, 0});
    const cu::FVector u = cu::QuatRotateVec(q, {0, 0, 1});
    return {FromSharedDirection({r.X, r.Y, r.Z}), FromSharedDirection({u.X, u.Y, u.Z}), FromSharedDirection({f.X, f.Y, f.Z}),
            FromSharedPoint(location)};
}

// `offset` [right, up, ahead] in metres from `at`, along the level heading of
// `forward` with world up.
inline V3 AlongHeading(const V3& at, const V3& forward, const double (&offset)[3]) {
    const double n = std::sqrt(forward.x * forward.x + forward.z * forward.z);
    const V3 ahead = n > 1e-6 ? V3{forward.x / n, 0, forward.z / n} : V3{0, 0, -1};
    const V3 right{-ahead.z, 0, ahead.x};
    return {at.x + right.x * offset[0] + ahead.x * offset[2], at.y + offset[1], at.z + right.z * offset[0] + ahead.z * offset[2]};
}

}  // namespace uht::avalanche2
