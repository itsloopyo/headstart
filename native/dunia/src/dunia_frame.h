// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// A Dunia camera to and from the shared view frame (view_types.h).
//
// The engine keeps a view as an eye and unit forward and up vectors, in metres,
// in a right-handed world with X right, Y forward and Z up (far-cry-4-headtracking's
// notes and far-cry-6-headtracking's). That is
// CryEngine's world, so swapping X and Y takes a Dunia vector to the shared
// frame the same way native/cry/src/cry_frame.h does.
namespace uht::dunia::frame {

namespace cu = ::cameraunlock::unreal;

struct V3 {
    float x = 0, y = 0, z = 0;
};

inline cu::FVector Swap(double x, double y, double z) { return {y, x, z}; }

inline double Length(const V3& v) { return std::sqrt(double(v.x) * v.x + double(v.y) * v.y + double(v.z) * v.z); }

inline bool Finite(const V3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Forward and up both unit length and at right angles: a camera this code
// can turn and give back without changing what it does not mean to.
inline bool Orthonormal(const V3& f, const V3& u) {
    if (!Finite(f) || !Finite(u)) return false;
    const double dot = double(f.x) * u.x + double(f.y) * u.y + double(f.z) * u.z;
    return std::fabs(Length(f) - 1) < 1e-3 && std::fabs(Length(u) - 1) < 1e-3 && std::fabs(dot) < 1e-3;
}

inline void FromCamera(const V3& eye, const V3& forward, const V3& up, Vec3& location, Rot& rotation) {
    const cu::FVector f = Swap(forward.x, forward.y, forward.z);
    const cu::FVector u = Swap(up.x, up.y, up.z);
    // right = up x forward in the shared (left-handed) frame.
    const cu::FVector r{u.Y * f.Z - u.Z * f.Y, u.Z * f.X - u.X * f.Z, u.X * f.Y - u.Y * f.X};
    const cu::FVector t = Swap(eye.x * 100.0, eye.y * 100.0, eye.z * 100.0);
    location = {t.X, t.Y, t.Z};
    // The rotation whose columns are forward, right and up, as a quaternion.
    const double r00 = f.X, r01 = r.X, r02 = u.X;
    const double r10 = f.Y, r11 = r.Y, r12 = u.Y;
    const double r20 = f.Z, r21 = r.Z, r22 = u.Z;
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

inline void ToCamera(const Vec3& location, const Rot& rotation, V3& eye, V3& forward, V3& up) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector u = cu::QuatRotateVec(q, {0, 0, 1});
    // Swap is its own inverse.
    const cu::FVector df = Swap(f.X, f.Y, f.Z), du = Swap(u.X, u.Y, u.Z);
    const cu::FVector dt = Swap(location.x / 100.0, location.y / 100.0, location.z / 100.0);
    forward = {static_cast<float>(df.X), static_cast<float>(df.Y), static_cast<float>(df.Z)};
    up = {static_cast<float>(du.X), static_cast<float>(du.Y), static_cast<float>(du.Z)};
    eye = {static_cast<float>(dt.X), static_cast<float>(dt.Y), static_cast<float>(dt.Z)};
}

// The camera for the view the pose code gave back for the one FromCamera read
// as `cleanLocation` and `cleanRotation`. `eye`, `forward` and `up` hold the
// game's camera and are left as they are when the view was given back
// unchanged: the way through angles and back is not exact in floats, so a
// camera nothing moved would otherwise come out an ulp off the game's own.
inline void ToCamera(const Vec3& cleanLocation, const Rot& cleanRotation, const Vec3& location, const Rot& rotation, V3& eye,
                     V3& forward, V3& up) {
    if (location.x == cleanLocation.x && location.y == cleanLocation.y && location.z == cleanLocation.z &&
        rotation.pitch == cleanRotation.pitch && rotation.yaw == cleanRotation.yaw && rotation.roll == cleanRotation.roll)
        return;
    ToCamera(location, rotation, eye, forward, up);
}

}  // namespace uht::dunia::frame
