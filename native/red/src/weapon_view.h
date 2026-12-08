// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "vec3.h"

// The weapon and the arms are drawn in a pass of their own, magnified by their
// own zoom: aiming zooms the world by the camera's zoom override and the weapon
// by its weapon zoom override (1.50 and 1.00 on the Satara, 1.70 and 1.96 on the
// Grad's long scope; cyberpunk-2077-headtracking modules/weapon_view.lua). With
// the view on the clean aim that costs nothing, since the weapon sits on the
// view's axis. With the head turned the weapon's sight line is off to one side,
// and the weapon pass throws it a different distance across the frame than the
// world pass throws the aim point, by the ratio of the two zooms.
//
// The fix, ported from that mod (verified in game there): the rig the camera, the
// arms and the weapon hang off is turned about the drawn eye so the weapon pass
// draws the sight line where the world pass draws the aim, and the camera takes
// the opposite turn so the view, the aim and the shot stay where they were.
//
// Pure math in REDengine's frame (metres, X right, Y forward, Z up; quaternions
// x, y, z, w turning local axes into the parent's), so it runs under the tests.
namespace uht::red::weapon_view {

using namespace ::uht::vec;
struct Q {
    double x = 0, y = 0, z = 0, w = 1;
};
// A rigid transform: a point p in its frame lies at pos + rot * p in the parent's.
struct Xf {
    Q rot;
    V3 pos;
};

inline Q Mul(const Q& a, const Q& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q Conj(const Q& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Q Normalized(const Q& q) {
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline V3 Turn(const Q& q, const V3& v) {
    const V3 u{q.x, q.y, q.z};
    const V3 t = Scale(Cross(u, v), 2.0);
    return Add(Add(v, Scale(t, q.w)), Cross(u, t));
}
// The angle a unit quaternion turns through, in degrees.
inline double AngleDeg(const Q& q) { return 2.0 * std::acos(std::fmin(1.0, std::fabs(q.w))) * 57.29577951308232; }

inline Xf Compose(const Xf& a, const Xf& b) { return {Normalized(Mul(a.rot, b.rot)), Add(a.pos, Turn(a.rot, b.pos))}; }
inline Xf Inverse(const Xf& a) {
    const Q c = Conj(a.rot);
    return {c, Scale(Turn(c, a.pos), -1.0)};
}

// The orientation of a frame whose X, Y and Z axes lie along these unit vectors
// (a world matrix's rows, as REDengine's GetLocalToWorld gives them).
inline Q FromAxes(const V3& x, const V3& y, const V3& z) {
    // Shepperd's method on the rotation matrix with the axes as its columns.
    const double m00 = x.x, m10 = x.y, m20 = x.z, m01 = y.x, m11 = y.y, m21 = y.z, m02 = z.x, m12 = z.y, m22 = z.z;
    const double tr = m00 + m11 + m22;
    Q q;
    if (tr > 0) {
        const double s = std::sqrt(tr + 1.0) * 2.0;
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
    return Normalized(q);
}

// The shortest arc taking unit a onto unit b. The two are never near opposite
// here: b is a with its part across the view rescaled.
inline Q Arc(const V3& a, const V3& b) {
    const V3 c = Cross(a, b);
    return Normalized({c.x, c.y, c.z, 1.0 + Dot(a, b)});
}

// The world magnification each pass is drawn at, measured in game by that mod:
// the world's is the camera's zoom blended
// toward the override value by the override weight (1.250 at half weight on 1.5);
// the weapon's is weight times value and never under 1 (1.004, 1.127, 1.351,
// 1.490, 1.508 for weights 0.5 to 1 on 1.5). The engine holds the weapon value at
// 0.1 while the weight ramps up at the start of an aim, which reads as 1, as the
// game draws it.
inline double WorldMagnification(double zoom, double weight, double value) { return zoom * (1.0 - weight) + value * weight; }
inline double WeaponMagnification(double weight, double value) { return std::fmax(1.0, weight * value); }

// The turn, about the drawn eye, that puts the weapon pass's sight line where
// the world pass draws it. The sight line runs from the clean eye along the
// clean forward; its point at the weapon's depth is where the weapon has to
// appear. In the drawn view's axes the direction to that point has its parts
// across the view divided by `ratio` (weapon magnification over world) and its
// forward part kept, and the turn is the shortest arc between the two.
inline Q TurnFor(const Q& drawn, const V3& drawnEye, const V3& cleanEye, const V3& cleanForward, double depth, double ratio) {
    const V3 v = Sub(Add(cleanEye, Scale(cleanForward, depth)), drawnEye);
    const V3 right = Turn(drawn, {1, 0, 0}), forward = Turn(drawn, {0, 1, 0}), up = Turn(drawn, {0, 0, 1});
    const V3 w = Add(Add(Scale(right, Dot(v, right) / ratio), Scale(forward, Dot(v, forward))), Scale(up, Dot(v, up) / ratio));
    const double nv = std::sqrt(Dot(v, v)), nw = std::sqrt(Dot(w, w));
    return Arc(Scale(v, 1.0 / nv), Scale(w, 1.0 / nw));
}

// The frames the turn is placed in, from the rig's and the camera's world and
// local transforms as the game reports them this frame: the rig's parent in the
// world, and the camera's parent in the rig's frame, which turning the rig does
// not change.
struct Frames {
    Xf rigParent, cameraParentInRig;
};
inline Frames FramesOf(const Xf& rigWorld, const Xf& rigLocal, const Xf& cameraWorld, const Xf& cameraLocal) {
    return {Compose(rigWorld, Inverse(rigLocal)), Compose(Inverse(rigWorld), Compose(cameraWorld, Inverse(cameraLocal)))};
}

// What to write. `rigParent` is the world transform of the frame the rig's
// local transform is in, `rigLocal` the rig's local transform as the game keeps
// it, `cameraParentInRig` the camera's parent frame in the rig's frame (which
// the turn does not change), `cameraLocal` the camera's local transform as the
// game keeps it, and `turn` a world rotation about the world point `pivot`.
// The rig is turned about the pivot, and the camera given the local transform
// that leaves its world transform where the game put it.
struct Placement {
    Xf rigLocal, cameraLocal;
};
inline Placement Place(const Xf& rigParent, const Xf& rigLocal, const Xf& cameraParentInRig, const Xf& cameraLocal, const Q& turn,
                       const V3& pivot) {
    const Xf about{turn, Sub(pivot, Turn(turn, pivot))};
    const Xf rig = Compose(rigParent, rigLocal);
    const Xf turnedRig = Compose(about, rig);
    const Xf camera = Compose(Compose(rig, cameraParentInRig), cameraLocal);
    Placement p;
    p.rigLocal = Compose(Inverse(rigParent), turnedRig);
    p.cameraLocal = Compose(Inverse(Compose(turnedRig, cameraParentInRig)), camera);
    return p;
}

}  // namespace uht::red::weapon_view
