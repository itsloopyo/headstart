// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/unreal/ue_math.h>

#include "vec3.h"
#include "view_types.h"

// The arithmetic of an MT Framework camera, with no game in it.
//
// uCamera keeps an eye (mCameraPos), what it looks at (mTargetPos) and an up
// (mCameraUp); the view is built from them. The world is Y up, in
// centimetres, and right-handed: the camera's right is forward x up. The
// shared frame (view_types.h) has forward x right = up, the other hand, so the
// world goes into it through a mirror: shared (forward, right, up) = (z, -x, y).
namespace uht::mtf {

namespace cu = ::cameraunlock::unreal;

inline constexpr double kDegPerRad = 180.0 / 3.14159265358979323846;

using namespace ::uht::vec;

inline V3 Normal(const V3& a) {
    const double n = Length(a);
    return n > 0 ? a * (1.0 / n) : V3{};
}

// The camera's axes in the world.
struct Axes {
    V3 right, up, forward;
};

// Right-handed: right = forward x up.
inline Axes AxesOf(const V3& eye, const V3& target, const V3& up) {
    const V3 f = Normal(target - eye);
    const V3 r = Normal(Cross(f, up));
    return {r, Cross(r, f), f};
}

// World +Y is shared up; the mirror is in the x.
inline cu::FVector ToSharedDir(const V3& v) { return {v.z, -v.x, v.y}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {-v.Y, v.Z, v.X}; }

inline void ToShared(const Axes& a, const V3& eye, Vec3& location, Rot& rotation) {
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(a.forward), ToSharedDir(a.right), ToSharedDir(a.up)));
    rotation = {r.Pitch, r.Yaw, r.Roll};
    const cu::FVector e = ToSharedDir(eye);
    location = {e.X, e.Y, e.Z};
}

inline Axes AxesFromShared(const Rot& rotation) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    return {FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0})), FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1})),
            FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}))};
}

inline V3 FromSharedPoint(const Vec3& p) { return FromSharedDir({p.x, p.y, p.z}); }

// The FOV across (degrees) of a view `fovY` degrees high at `aspect`, width
// over height; 0 when either is not above 0.
inline double HorizontalFovDeg(double fovY, double aspect) {
    return fovY > 0 && aspect > 0 ? ::cameraunlock::camera::fov::FromVertical(fovY, ::cameraunlock::camera::FovAxis::Horizontal, aspect) : 0;
}

}  // namespace uht::mtf
