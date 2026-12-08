// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The Witness's camera to and from the shared view frame (view_types.h).
//
// The engine keeps the camera's eye in metres in a right-handed world with z
// up, and its orientation as a quaternion (x y z w) whose own axes are x
// forward, y left and z up: the engine's tuning table spells the eye offset
// player_camera_forward, _left and _up, and turning (1, 0, 0) by the camera's
// quaternion gives the direction the screen-ray basis unprojects its centre
// to (the-witness-headtracking's notes, "Camera state"). Mirroring y
// takes a Witness vector to the shared frame, and the quaternion (x, y, z, w)
// of a turn to (-x, y, -z, w). That mod settled the turn in game with yaw and
// roll mirrored and pitch not (its src/camera/pose_conversion.cpp), which is
// what the mirror gives the shared maths.
namespace uht::thekla {

namespace cu = ::cameraunlock::unreal;

using namespace ::uht::vec;

struct Quat {
    double x = 0, y = 0, z = 0, w = 1;
};

inline Quat Mul(const Quat& a, const Quat& b) {
    const cu::FQuat4d q = cu::QuatMul({a.x, a.y, a.z, a.w}, {b.x, b.y, b.z, b.w});
    return {q.X, q.Y, q.Z, q.W};
}
inline Quat Conjugate(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Quat Normalized(const Quat& q) {
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline V3 Rotate(const Quat& q, const V3& v) {
    const cu::FVector r = cu::QuatRotateVec({q.x, q.y, q.z, q.w}, {v.x, v.y, v.z});
    return {r.X, r.Y, r.Z};
}
inline V3 Forward(const Quat& q) { return Rotate(q, {1, 0, 0}); }

inline Vec3 ToSharedPoint(const V3& p) { return {p.x * kCmPerMetre, -p.y * kCmPerMetre, p.z * kCmPerMetre}; }
inline V3 FromSharedPoint(const Vec3& p) { return {p.x / kCmPerMetre, -p.y / kCmPerMetre, p.z / kCmPerMetre}; }
inline V3 FromSharedDir(const Vec3& d) { return {d.x, -d.y, d.z}; }

inline Rot ToShared(const Quat& q) {
    const cu::FRotator r = cu::QuatToRotator({-q.x, q.y, -q.z, q.w});
    return {r.Pitch, r.Yaw, r.Roll};
}
inline Quat FromShared(const Rot& r) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll);
    return Normalized({-q.X, q.Y, -q.Z, q.W});
}

// The render camera's screen-ray basis, as the unproject reads it: a UV
// (u, v) is the direction corner + 2*scale*u*axisU + 2*scale*v*axisV - origin,
// u from 0 at the left edge to 1 at the right, v from 0 at the bottom up.
struct ScreenBasis {
    double scale = 0;
    V3 origin, corner, axisU, axisV;
};

inline V3 Unproject(const ScreenBasis& b, double u, double v) {
    return b.corner + b.axisU * (2 * b.scale * u) + b.axisV * (2 * b.scale * v) - b.origin;
}

// The basis as the camera turned by `turn` (about its origin) draws it.
inline ScreenBasis Turned(const ScreenBasis& b, const Quat& turn) {
    ScreenBasis t = b;
    t.corner = b.origin + Rotate(turn, b.corner - b.origin);
    t.axisU = Rotate(turn, b.axisU);
    t.axisV = Rotate(turn, b.axisV);
    return t;
}

// The turn that takes the clean camera's orientation to the posed one, in
// the world's frame: what turns the clean screen into the drawn one.
inline Quat HeadTurn(const Quat& posed, const Quat& clean) { return Normalized(Mul(posed, Conjugate(clean))); }

// The head bone's override, a 4x4 matrix in rows that turns column vectors,
// as the body's update writes it (+A6640, the product of two turns built at
// +A6BDB and +A6C38): Rx(a) * Rz(b), with a the camera's turn off the body's
// facing (left positive) and b the camera's pitch (up positive) from the
// getter at +240FA0, negated at +A6C4D. a is a smoothed turn off the body's
// facing (through body + 0x27C), held within -60 and 60 degrees by the floats
// at +518300 and +5182A0 (+A6B14) and negated at +A6B8C, so it never comes
// near a half turn. HeadAngles reads a and b back.
inline void HeadAngles(const float* m, double& a, double& b) {
    b = std::atan2(-m[1], m[0]);
    a = std::atan2(-m[6], m[10]);
}

inline void SetHeadAngles(float* m, double a, double b) {
    const double ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
    const double r[3][3] = {{cb, -sb, 0}, {ca * sb, ca * cb, -sa}, {sa * sb, sa * cb, ca}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m[4 * i + j] = static_cast<float>(r[i][j]);
}

// The override with the head's turn to the right and pitch up (radians)
// added to the game's own: a less `right`, b less `up`. Each sum is held
// within `turnLimit` and `pitchLimit`, or within the game's own value where
// that is already further out.
inline void TurnHead(float* m, double right, double up, double turnLimit, double pitchLimit) {
    double a = 0, b = 0;
    HeadAngles(m, a, b);
    const auto held = [](double value, double game, double limit) {
        return std::clamp(value, std::min(-limit, game), std::max(limit, game));
    };
    SetHeadAngles(m, held(a - right, a, turnLimit), held(b - up, b, pitchLimit));
}

// The v at the top of the screen, for a vertical FOV in radians: the screen
// is 2 * scale wide (u 0 to 1) and 2 * d * tan(fov / 2) high, d the eye's
// distance from the screen's plane.
inline double VTop(const ScreenBasis& b, double fovRad) {
    const V3 normal = Cross(b.axisU, b.axisV);
    const double d = std::fabs(Dot(b.corner - b.origin, normal)) / Length(normal);
    return d * std::tan(fovRad / 2) / b.scale;
}

// Whether a UV is on the screen; `vTop` 0 leaves the top unchecked.
inline bool OnScreen(double u, double v, double vTop) { return u >= 0 && u <= 1 && v >= 0 && (vTop <= 0 || v <= vTop); }

// Where a direction from the basis's eye meets its screen, as a UV: the
// unproject run backwards (a 3x3 solve of corner + a*U' + b*V' = k*dir).
// False when the direction is behind the eye or along the screen's plane.
inline bool Project(const ScreenBasis& b, const V3& direction, double& u, double& v) {
    const V3 c1 = b.axisU * (2 * b.scale), c2 = b.axisV * (2 * b.scale), c3 = direction * -1.0;
    const V3 rhs = (b.corner - b.origin) * -1.0;
    const auto det = [](const V3& a, const V3& bb, const V3& c) { return Dot(a, Cross(bb, c)); };
    const double d = det(c1, c2, c3);
    if (!(std::fabs(d) > 1e-12)) return false;
    u = det(rhs, c2, c3) / d;
    v = det(c1, rhs, c3) / d;
    const double k = det(c1, c2, rhs) / d;
    if (!std::isfinite(u) || !std::isfinite(v) || !std::isfinite(k)) return false;
    // In front with some room: a point next to the eye's plane would land in a
    // vertex buffer as a coordinate in the millions.
    return k * Length(direction) > 1e-3 * Length(b.corner - b.origin);
}

}  // namespace uht::thekla
