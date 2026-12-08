// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of CATHODE's camera (Alien: Isolation), with no game in it.
//
// A camera entity keeps its orientation as a unit quaternion (x, y, z, w) and
// its eye as a position, in metres. The quaternion carries the camera's own
// axes into the world: +x screen right, +y screen up, +z into the screen (the
// engine's cached forward is that quaternion applied to +z;
// alien-isolation-headtracking src/AlienIsolationHeadTracking/engine_camera_hooks.cpp:338-343).
// World up is +y (head_transform.h:23 there). Camera and world are both
// left-handed, so the shared frame (view_types.h: X forward, Y right, Z up,
// left-handed too) takes world z as X, x as Y and y as Z, with no sign flipped.
namespace uht::cathode {

namespace cu = ::cameraunlock::unreal;

using namespace ::uht::vec;

// x, y, z, w as the engine stores it.
struct Quat {
    double x = 0, y = 0, z = 0, w = 1;
};

inline double Norm(const Quat& q) { return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); }
inline bool IsUnit(const Quat& q) { return std::isfinite(Norm(q)) && std::fabs(Norm(q) - 1.0) < 1e-3; }

inline V3 Rotate(const Quat& q, const V3& v) {
    const cu::FVector r = cu::QuatRotateVec({q.x, q.y, q.z, q.w}, {v.x, v.y, v.z});
    return {r.X, r.Y, r.Z};
}

// The product in Rotate's convention: a * b turns by b, then by a.
inline Quat Mul(const Quat& a, const Quat& b) {
    const auto q = cu::QuatMul({a.x, a.y, a.z, a.w}, {b.x, b.y, b.z, b.w});
    return {q.X, q.Y, q.Z, q.W};
}

// `from` turned on by `multiplier` times the world turn that takes `from` to
// `to`, about the same axis: a lamp that leads the head. Both unit.
inline Quat ScaledTurn(const Quat& from, const Quat& to, double multiplier) {
    const cu::FQuat4d f{from.x, from.y, from.z, from.w};
    const cu::FQuat4d q = cu::QuatMul(::cameraunlock::effects::FollowTurn(f, {to.x, to.y, to.z, to.w}, multiplier), f);
    return {q.X, q.Y, q.Z, q.W};
}

// A camera as the engine has it: eye in metres and orientation.
struct Camera {
    V3 eye;
    Quat orientation;
    V3 Right() const { return Rotate(orientation, {1, 0, 0}); }
    V3 Up() const { return Rotate(orientation, {0, 1, 0}); }
    V3 Forward() const { return Rotate(orientation, {0, 0, 1}); }
};

inline cu::FVector ToSharedDir(const V3& v) { return {v.z, v.x, v.y}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {v.Y, v.Z, v.X}; }

inline void ToShared(const Camera& c, Vec3& eye, Rot& view) {
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(c.Forward()), ToSharedDir(c.Right()), ToSharedDir(c.Up())));
    view = {r.Pitch, r.Yaw, r.Roll};
    const cu::FVector e = ToSharedDir(c.eye);
    eye = {e.X * kCmPerMetre, e.Y * kCmPerMetre, e.Z * kCmPerMetre};
}

inline Camera FromShared(const Vec3& eye, const Rot& view) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    const V3 forward = FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}));
    const V3 right = FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0}));
    const V3 up = FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1}));
    const cu::FQuat4d e = cu::QuatFromAxes({right.x, right.y, right.z}, {up.x, up.y, up.z}, {forward.x, forward.y, forward.z});
    Camera c;
    c.orientation = {e.X, e.Y, e.Z, e.W};
    c.eye = FromSharedDir({eye.x / kCmPerMetre, eye.y / kCmPerMetre, eye.z / kCmPerMetre});
    return c;
}

// The same rotation as `q` from the hemisphere nearer `other`, so writing it
// over `other` and comparing later is exact.
inline Quat SameHemisphere(const Quat& q, const Quat& other) {
    if (q.x * other.x + q.y * other.y + q.z * other.z + q.w * other.w >= 0) return q;
    return {-q.x, -q.y, -q.z, -q.w};
}

// Where the world point `p` falls in the picture drawn from `view`, in NDC
// (x right, y up, -1..1 at the edges), for a view `tanHalfX` and `tanHalfY`
// wide. Nothing when the point is behind or at the eye.
struct Ndc {
    double x = 0, y = 0;
};
inline std::optional<Ndc> Project(const Camera& view, const V3& p, double tanHalfX, double tanHalfY) {
    const V3 v = Sub(p, view.eye);
    const double f = Dot(v, view.Forward());
    if (!(f > 1e-4)) return std::nullopt;
    return Ndc{Dot(v, view.Right()) / f / tanHalfX, Dot(v, view.Up()) / f / tanHalfY};
}

// The tangents of half the frame's view across (x) and up (y), from the
// publish's vertical field of view in degrees and the frame's width over
// height. Nothing while either is not one a frame is drawn with.
struct TanHalves {
    double x = 0, y = 0;
};
inline std::optional<TanHalves> TanHalvesOf(double fovDeg, std::optional<double> aspect) {
    if (!aspect || !(fovDeg > 1 && fovDeg < 170)) return std::nullopt;
    const double tanHalfY = std::tan(fovDeg * kPi / 360.0);
    return TanHalves{tanHalfY * *aspect, tanHalfY};
}

// The horizontal field of view of `halves`, degrees; 0 without them.
inline double HorizontalFovDeg(std::optional<TanHalves> halves) {
    return halves ? 2.0 * std::atan(halves->x) * 180.0 / kPi : 0.0;
}

// The aim's point: `distance` metres down the clean view, or far enough down
// it to stand for a point at infinity when nothing was hit.
constexpr double kNoHitMetres = 1.0e5;
inline V3 AimPoint(const Camera& clean, std::optional<double> distance) {
    return Add(clean.eye, Scale(clean.Forward(), distance.value_or(kNoHitMetres)));
}

}  // namespace uht::cathode
