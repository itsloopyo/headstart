// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "rw_types.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of a RenderWare view, with no game in it.
//
// A camera frame's matrix is camera-to-world: `at` is where the camera looks,
// `up` is screen up, and `right` points to screen LEFT in RenderWare's own
// convention (its Direct3D drivers negate it when they build the view
// transform). Whether a game's camera keeps that convention is measured, not
// assumed: `Handedness` says which way its `right` points. The worlds these
// games use are right-handed with Z up, in game units; the shared frame
// (view_types.h) is Unreal's, left-handed, so world Y is negated on the way in
// and out, which keeps screen right on screen right.
namespace uht::rw {

namespace cu = ::cameraunlock::unreal;

// A matrix whose 3x3 is further than this from a rotation (OrthonormalError)
// is scaled or sheared, and is not taken for a camera, a bone or a body.
inline constexpr double kMostSkew = 0.02;

using namespace ::uht::vec;

inline V3 Load(const float* v) { return {v[0], v[1], v[2]}; }
inline void Store(const V3& v, float* out) {
    out[0] = static_cast<float>(v.x);
    out[1] = static_cast<float>(v.y);
    out[2] = static_cast<float>(v.z);
}
inline V3 Normalized(const V3& a) {
    const double n = Length(a);
    return n > 0 ? a * (1.0 / n) : a;
}
// `v` along the ground (z up).
inline V3 Flat(const V3& v) { return {v.x, v.y, 0}; }

// A world vector in a frame with z up, in which the heading arithmetic is
// written; it is its own inverse. With z up (the GTA games, Bully) it is `v`
// itself. With y up (Manhunt) it is the half turn about (0, 1, 1) that takes
// y to z, a rotation, so a heading of 0 faces the world's +z and grows toward
// +x, as Manhunt's own code takes a heading (fpatan of x over z).
inline V3 Ground(const V3& v) { return WorldYUp() ? V3{-v.x, v.z, v.y} : v; }

// An affine map p -> x*p.x + y*p.y + z*p.z + t: an RwMatrix read as the
// function it applies to a point (right, up, at and pos).
struct Affine {
    V3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, t{};

    V3 Point(const V3& p) const { return x * p.x + y * p.y + z * p.z + t; }
    V3 Vector(const V3& v) const { return x * v.x + y * v.y + z * v.z; }
};

inline Affine FromMatrix(const Matrix& m) { return {Load(m.right), Load(m.up), Load(m.at), Load(m.pos)}; }

// Writes the map into `m`, leaving its flags and padding as they were.
inline void ToMatrix(const Affine& a, Matrix& m) {
    Store(a.x, m.right);
    Store(a.y, m.up);
    Store(a.z, m.at);
    Store(a.t, m.pos);
}

// (a after b): b first, then a.
inline Affine Compose(const Affine& a, const Affine& b) { return {a.Vector(b.x), a.Vector(b.y), a.Vector(b.z), a.Point(b.t)}; }

// The inverse of a rigid map (orthonormal rotation, any translation).
inline Affine InverseRigid(const Affine& a) {
    Affine inv;
    inv.x = {a.x.x, a.y.x, a.z.x};
    inv.y = {a.x.y, a.y.y, a.z.y};
    inv.z = {a.x.z, a.y.z, a.z.z};
    inv.t = inv.Vector(a.t) * -1.0;
    return inv;
}

// How far `a`'s 3x3 is from a rotation: the worst unit length or right angle error.
inline double OrthonormalError(const Affine& a) {
    double e = 0;
    e = std::fmax(e, std::fabs(Length(a.x) - 1));
    e = std::fmax(e, std::fabs(Length(a.y) - 1));
    e = std::fmax(e, std::fabs(Length(a.z) - 1));
    e = std::fmax(e, std::fabs(Dot(a.x, a.y)));
    e = std::fmax(e, std::fabs(Dot(a.x, a.z)));
    e = std::fmax(e, std::fabs(Dot(a.y, a.z)));
    return e;
}

// Whether a game's copy of the camera (camera-to-world, or the world-to-camera
// inverse when `toWorld` is false) stands where `frame` does: a camera-to-world
// copy sits at its eye, a world-to-camera copy takes its eye to the origin.
// The copy's axes may be ordered and signed as the game likes.
inline bool CopyMatches(const Affine& copy, bool toWorld, const Affine& frame, double toleranceUnits) {
    if (OrthonormalError(copy) > kMostSkew) return false;
    return toWorld ? Length(copy.t - frame.t) < toleranceUnits : Length(copy.Point(frame.t)) < toleranceUnits;
}

// A copy of the camera moved by `delta` (the posed frame after the inverse of
// the frame the copy was made from), in the copy's own axes.
inline Affine PosedCopy(const Affine& copy, bool toWorld, const Affine& delta) {
    return toWorld ? Compose(delta, copy) : Compose(copy, InverseRigid(delta));
}

// A camera frame's axes and eye in the world.
struct CameraAxes {
    V3 forward, up, screenRight, eye;
};

// +1 when the frame's `right` points to screen left (RenderWare's own
// convention: right == up x at), -1 when it points to screen right.
inline int Handedness(const Affine& frame) { return Dot(frame.x, Cross(frame.y, frame.z)) >= 0 ? 1 : -1; }

inline CameraAxes Axes(const Affine& frame, int handedness) {
    return {frame.z, frame.y, frame.x * -static_cast<double>(handedness), frame.t};
}

inline Affine FrameOf(const CameraAxes& c, int handedness) {
    return {c.screenRight * -static_cast<double>(handedness), c.up, c.forward, c.eye};
}

// The shared frame has Z up and is left-handed: a Z-up world's Y is negated,
// and a Y-up world's Y and Z are swapped.
inline cu::FVector ToSharedDir(const V3& v) { return WorldYUp() ? cu::FVector{v.x, v.z, v.y} : cu::FVector{v.x, -v.y, v.z}; }
inline V3 FromSharedDir(const cu::FVector& v) { return WorldYUp() ? V3{v.X, v.Z, v.Y} : V3{v.X, -v.Y, v.Z}; }

// A camera as the shared frame: centimetres, `cmPerUnit` to the game unit.
inline void ToShared(const CameraAxes& c, double cmPerUnit, Vec3& eye, Rot& view) {
    const cu::FRotator r =
        cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(c.forward), ToSharedDir(c.screenRight), ToSharedDir(c.up)));
    view = {r.Pitch, r.Yaw, r.Roll};
    const cu::FVector at = ToSharedDir(c.eye);
    eye = {at.X * cmPerUnit, at.Y * cmPerUnit, at.Z * cmPerUnit};
}

// The way back.
inline CameraAxes FromShared(const Vec3& eye, const Rot& view, double cmPerUnit) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    CameraAxes c;
    c.forward = FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}));
    c.screenRight = FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0}));
    c.up = FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1}));
    c.eye = FromSharedDir({eye.x / cmPerUnit, eye.y / cmPerUnit, eye.z / cmPerUnit});
    return c;
}

// Where a screen point (fractions of the width and height from the top left)
// looks, as a world direction, through a camera whose view window at distance
// one is `halfWidth` by `halfHeight` (RwCamera.viewWindow).
inline V3 RayThrough(const CameraAxes& c, double fx, double fy, double halfWidth, double halfHeight) {
    const double nx = fx * 2 - 1, ny = 1 - fy * 2;
    return Normalized(c.forward + c.screenRight * (nx * halfWidth) + c.up * (ny * halfHeight));
}

// Where a world point lands on screen through a camera, as fractions of the
// width and height from the top left; false when it is behind the camera.
inline bool Project(const CameraAxes& c, const V3& point, double halfWidth, double halfHeight, double& fx, double& fy) {
    const V3 rel = point - c.eye;
    const double depth = Dot(rel, c.forward);
    if (depth <= 1e-6) return false;
    const double nx = Dot(rel, c.screenRight) / (depth * halfWidth);
    const double ny = Dot(rel, c.up) / (depth * halfHeight);
    fx = (nx + 1) * 0.5;
    fy = (1 - ny) * 0.5;
    return true;
}

// The horizontal field of view, in degrees, of a view window half-width.
inline double HorizontalFovDeg(double halfWidth) { return 2.0 * std::atan(halfWidth) * 180.0 / kPi; }

}  // namespace uht::rw
