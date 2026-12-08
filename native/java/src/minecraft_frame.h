// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "view_types.h"

// Minecraft's frame against the shared one (view_types.h). Minecraft: metres,
// X east, Y up, Z south; yaw 0 faces +Z and grows turning right (90 faces
// west); pitch (xRot) grows looking down. Its yaw 0 forward, +Z, is the shared
// +X, and turning right takes it to west, -X, which is the shared +Y.
namespace uht::java::minecraft {

struct View {
    double yaw = 0, pitch = 0;  // degrees, Camera.yRot and xRot
    double x = 0, y = 0, z = 0;  // metres
};

inline Vec3 ToShared(double x, double y, double z) { return {z * 100.0, -x * 100.0, y * 100.0}; }

inline void FromShared(const Vec3& v, double& x, double& y, double& z) {
    x = -v.y / 100.0;
    y = v.z / 100.0;
    z = v.x / 100.0;
}

inline void ToShared(const View& in, Vec3& location, Rot& rotation) {
    location = ToShared(in.x, in.y, in.z);
    rotation = {-in.pitch, in.yaw, 0.0};
}

// `rollZ` is the angle, in degrees, for the camera quaternion's rotateZ: the
// fleet mod rolls by the tracker's roll there (CameraTracking.applyRoll), and
// the shared roll is the tracker's negated.
inline View FromShared(const Vec3& location, const Rot& rotation, double& rollZ) {
    View out;
    FromShared(location, out.x, out.y, out.z);
    out.yaw = rotation.yaw;
    out.pitch = -rotation.pitch;
    rollZ = -rotation.roll;
    return out;
}

}  // namespace uht::java::minecraft
