// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>

#include <cameraunlock/unreal/ue_math.h>

#include "vec3.h"
#include "view_types.h"

// The arithmetic of ObsCure's cameras, with no game in it.
//
// A CZoeCamera keeps its eye and three axes and builds a Direct3D view from
// them: `right` is screen right, `up` screen up, `forward` into the screen.
// The world is right-handed with Z up (looking along +X, screen right is -Y),
// so world Y is negated on the way into the shared frame (view_types.h) and out.
namespace uht::obscure {

namespace cu = ::cameraunlock::unreal;

// Game units are centimetres: a character's head bone sits 161 cm above its feet.
constexpr double kCmPerUnit = 1.0;

using namespace ::uht::vec;

inline V3 Load(const float* v) { return {v[0], v[1], v[2]}; }
inline void Store(const V3& v, float* out) {
    out[0] = static_cast<float>(v.x);
    out[1] = static_cast<float>(v.y);
    out[2] = static_cast<float>(v.z);
}

// A camera's eye and axes in the world, in game units.
struct CameraAxes {
    V3 eye, right, up, forward;
};

inline cu::FVector ToSharedDir(const V3& v) { return {v.x, -v.y, v.z}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {v.X, -v.Y, v.Z}; }

// A camera as the shared frame: centimetres, `cmPerUnit` to the game unit.
inline void ToShared(const CameraAxes& c, double cmPerUnit, Vec3& eye, Rot& view) {
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(c.forward), ToSharedDir(c.right), ToSharedDir(c.up)));
    view = {r.Pitch, r.Yaw, r.Roll};
    eye = {c.eye.x * cmPerUnit, -c.eye.y * cmPerUnit, c.eye.z * cmPerUnit};
}

inline CameraAxes FromShared(const Vec3& eye, const Rot& view, double cmPerUnit) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    CameraAxes c;
    c.forward = FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}));
    c.right = FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0}));
    c.up = FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1}));
    c.eye = {eye.x / cmPerUnit, -eye.y / cmPerUnit, eye.z / cmPerUnit};
    return c;
}

// The horizontal field of view, in degrees, of a camera's half angle in radians.
inline double FovDeg(double halfFovRad) { return 2.0 * halfFovRad * 180.0 / 3.14159265358979323846; }

}  // namespace uht::obscure
