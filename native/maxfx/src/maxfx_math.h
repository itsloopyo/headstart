// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of a MAX-FX camera, with no game in it.
//
// A P_BaseObject keeps its matrix to its parent as four rows of three floats,
// for row vectors: a point p goes to p.x * row0 + p.y * row1 + p.z * row2 +
// row3 (P_BaseObject::calculateObjectToWorldMatrix multiplies the rows into
// the parent's that way in both games' e2mfc.dll). The Direct3D 8 driver hands
// the inverse of a camera's world matrix to Direct3D as its view transform
// (P_D3D::DRV_setViewMatrix, then convertMatrix, exports of e2_d3d8_driver_mfc.dll),
// and the camera's projection scale keeps +z as +z (P_Camera::prepare writes
// 1 on the diagonal for it), so in a camera's own frame x is screen right, y
// screen up and z where it looks, Direct3D's left-handed convention. The
// world's up is +y: P_BaseObject::lookAt's default up is (0, 1, 0), and Max
// Payne 2's physics pulls along (0, -9.81, 0) (X_PhysicalSimulationMFC.dll),
// which also gives its unit as the metre.
//
// The shared frame (view_types.h) is left-handed too, with x forward, y right
// and z up, so a world vector (x, y, z) goes into it as (z, x, y).
namespace uht::maxfx {

namespace cu = ::cameraunlock::unreal;

inline constexpr double kDeg = kPi / 180.0;

// A matrix whose 3x3 is further than this from a rotation is scaled or
// sheared, and is not posed.
inline constexpr double kMostSkew = 0.02;

using namespace ::uht::vec;

// The four rows of a P_BaseObject's matrix to its parent, as the engine lays
// them out: right, up, forward, then the position.
struct Rows {
    float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};

    bool RowEquals(const Rows& o, int row) const {
        return m[row * 3] == o.m[row * 3] && m[row * 3 + 1] == o.m[row * 3 + 1] && m[row * 3 + 2] == o.m[row * 3 + 2];
    }
    void CopyRow(const Rows& from, int row) {
        for (int i = 0; i < 3; ++i) m[row * 3 + i] = from.m[row * 3 + i];
    }
};

struct CameraAxes {
    V3 right, up, forward, eye;
};

inline V3 Row(const Rows& r, int i) { return {r.m[i * 3], r.m[i * 3 + 1], r.m[i * 3 + 2]}; }

inline void SetRow(Rows& r, int i, const V3& v) {
    r.m[i * 3] = static_cast<float>(v.x);
    r.m[i * 3 + 1] = static_cast<float>(v.y);
    r.m[i * 3 + 2] = static_cast<float>(v.z);
}

inline CameraAxes AxesOf(const Rows& r) { return {Row(r, 0), Row(r, 1), Row(r, 2), Row(r, 3)}; }

inline Rows RowsOf(const CameraAxes& c) {
    Rows r;
    SetRow(r, 0, c.right);
    SetRow(r, 1, c.up);
    SetRow(r, 2, c.forward);
    SetRow(r, 3, c.eye);
    return r;
}

// The worst unit length or right angle error of the three axes.
inline double OrthonormalError(const CameraAxes& c) {
    double e = 0;
    e = std::fmax(e, std::fabs(Length(c.right) - 1));
    e = std::fmax(e, std::fabs(Length(c.up) - 1));
    e = std::fmax(e, std::fabs(Length(c.forward) - 1));
    e = std::fmax(e, std::fabs(Dot(c.right, c.up)));
    e = std::fmax(e, std::fabs(Dot(c.right, c.forward)));
    e = std::fmax(e, std::fabs(Dot(c.up, c.forward)));
    return e;
}

// +1 when right x up points along forward.
inline int Handedness(const CameraAxes& c) { return Dot(Cross(c.right, c.up), c.forward) >= 0 ? 1 : -1; }

inline cu::FVector ToSharedDir(const V3& v) { return {v.z, v.x, v.y}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {v.Y, v.Z, v.X}; }

// A camera as the shared frame: centimetres, `cmPerUnit` to the game unit.
inline void ToShared(const CameraAxes& c, double cmPerUnit, Vec3& eye, Rot& view) {
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(c.forward), ToSharedDir(c.right), ToSharedDir(c.up)));
    view = {r.Pitch, r.Yaw, r.Roll};
    const cu::FVector e = ToSharedDir(c.eye);
    eye = {e.X * cmPerUnit, e.Y * cmPerUnit, e.Z * cmPerUnit};
}

// The way back.
inline CameraAxes FromShared(const Vec3& eye, const Rot& view, double cmPerUnit) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    CameraAxes c;
    c.forward = FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}));
    c.right = FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0}));
    c.up = FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1}));
    c.eye = FromSharedDir({eye.x / cmPerUnit, eye.y / cmPerUnit, eye.z / cmPerUnit});
    return c;
}

}  // namespace uht::maxfx
