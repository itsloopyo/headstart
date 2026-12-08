// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Unity's Vector3 and Quaternion as the engine lays them out (blittable, so the
// Mono host hands them to an internal call as they are), and where Unity's frame
// meets the shared view frame (view_types.h). Unity is metres with X right, Y up
// and Z forward; the shared frame is centimetres with X forward, Y right and Z
// up. Both are left-handed, so the axes only change places: a Unity vector
// (x, y, z) is (z, x, y) in the shared frame, and a quaternion's axis moves the
// same way. Used by both Unity backends (IL2CPP and Mono).
namespace uht::unity {

struct Vector3 {
    float x, y, z;
};

struct Quaternion {
    float x, y, z, w;
};

inline Vec3 ToShared(const Vector3& v) { return {v.z * 100.0, v.x * 100.0, v.y * 100.0}; }

inline Vector3 FromShared(const Vec3& v) {
    return {static_cast<float>(v.y / 100.0), static_cast<float>(v.z / 100.0), static_cast<float>(v.x / 100.0)};
}

inline Rot ToShared(const Quaternion& q) {
    const ::cameraunlock::unreal::FRotator r = ::cameraunlock::unreal::QuatToRotator({q.z, q.x, q.y, q.w});
    return {r.Pitch, r.Yaw, r.Roll};
}

inline Quaternion FromShared(const Rot& r) {
    const ::cameraunlock::unreal::FQuat4d q = ::cameraunlock::unreal::QuatFromEulerDeg(r.pitch, r.yaw, r.roll);
    return {static_cast<float>(q.Y), static_cast<float>(q.Z), static_cast<float>(q.X), static_cast<float>(q.W)};
}

}  // namespace uht::unity
