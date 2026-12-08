// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/rendering/weapon_pass_axes.h>

#include "cry1_frame.h"

// CryEngine 1 draws the first-person weapon in the renderer's near pass,
// through the world's camera with its FOV scaled down (0.6666 on Far Cry 1.4,
// cry1_discovery.h NearPass). The weapon is placed from the clean camera, so a
// head turn drawn through that narrower projection swings it further than the
// world, off the crosshair. The near pass is handed a view matrix of its own:
// the drawn view turned so the clean aim lands where the world's projection
// puts it (core rendering::WeaponPassAxes), with the lean's sideways part scaled down
// the same way, so the weapon moves by the parallax the world's FOV would give
// it.
namespace uht::cry1::weapon {

using frame::CryVec;

// A view's forward, right and up in Cry's world.
struct Axes {
    CryVec f, r, u;
};

inline double Dot(const CryVec& a, const CryVec& b) { return double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z; }

inline Axes AxesOf(const Rot& shared) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FQuat4d q = cu::QuatFromEulerDeg(shared.pitch, shared.yaw, shared.roll);
    const auto dir = [&](const cu::FVector& v) {
        const cu::FVector w = cu::QuatRotateVec(q, v);
        return frame::DirFromShared(Vec3{w.X, w.Y, w.Z});
    };
    return {dir({1, 0, 0}), dir({0, 1, 0}), dir({0, 0, 1})};
}

// The view matrix a CCamera keeps and both renderers load as it is (D3D's
// SetTransform and glLoadMatrixf): row vectors, a right-handed view space with
// x right, y up and the view down -z (the projection is
// D3DXMatrixPerspectiveFovRH / gluPerspective), so the columns are right, up
// and back and the last row is the eye's place along each.
inline void ViewMatrix(const CryVec& eye, const Axes& a, float m[16]) {
    const CryVec cols[3] = {a.r, a.u, {-a.f.x, -a.f.y, -a.f.z}};
    for (int j = 0; j < 3; ++j) {
        m[0 * 4 + j] = cols[j].x;
        m[1 * 4 + j] = cols[j].y;
        m[2 * 4 + j] = cols[j].z;
        m[3 * 4 + j] = static_cast<float>(-Dot(eye, cols[j]));
    }
    m[3] = m[7] = m[11] = 0.0f;
    m[15] = 1.0f;
}

// Whether `m` is the view matrix of a camera at `eye` facing `a`: each axis
// entry within 0.002, and the eye it was built from, read back through its own
// axes, within 2 cm plus 1e-5 of the eye's distance from the origin. The eye
// is compared rather than the last row, which carries the float rounding of
// the axes times that distance: in Far Cry's Training level, 1 km out, the
// last row came 2 cm off ours with the axes the same to 1e-4.
inline bool IsViewOf(const float m[16], const CryVec& eye, const Axes& a) {
    float want[16];
    ViewMatrix(eye, a, want);
    for (int i = 0; i < 12; ++i)
        if (!(std::fabs(double(m[i]) - want[i]) <= 0.002)) return false;
    const double tolerance = 0.02 + 1e-5 * std::sqrt(Dot(eye, eye));
    const double have[3] = {eye.x, eye.y, eye.z};
    for (int i = 0; i < 3; ++i) {
        double built = 0;
        for (int j = 0; j < 3; ++j) built -= double(m[12 + j]) * m[i * 4 + j];
        if (!(std::fabs(built - have[i]) <= tolerance)) return false;
    }
    return true;
}

// The tangents of a CCamera projection's half angles: the renderers build it
// with a vertical FOV of fov * projRatio and an aspect of 1 / projRatio
// (cry1_discovery.h NearPass), so `fov` is not the horizontal angle.
struct Tangents {
    double x = 0, y = 0;
};
inline Tangents HalfTangents(double fov, double projRatio) {
    const double y = std::tan(fov * projRatio / 2.0);
    return {y / projRatio, y};
}

// tan(the world's half angle) / tan(the near pass's): the near pass is handed
// the world's camera with its FOV times `fovScale`, and `nearFov` is that.
inline double TanRatio(double nearFov, double projRatio, double fovScale) {
    return HalfTangents(nearFov / fovScale, projRatio).y / HalfTangents(nearFov, projRatio).y;
}

// The near pass's view matrix. The weapon hangs off the clean camera
// (`cleanEye`, `clean`); the world is drawn from `drawnEye` along `drawn`.
inline void WeaponView(const CryVec& cleanEye, const Axes& clean, const CryVec& drawnEye, const Axes& drawn, double tanRatio,
                       float m[16]) {
    const auto row = [](const CryVec& v, float out[4]) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
        out[3] = 0.0f;
    };
    float c[3][4], d[3][4], out[3][4];
    row(clean.f, c[0]);
    row(clean.r, c[1]);
    row(clean.u, c[2]);
    row(drawn.f, d[0]);
    row(drawn.r, d[1]);
    row(drawn.u, d[2]);
    ::cameraunlock::rendering::WeaponPassAxes(c, d, tanRatio, out);
    const Axes w{{out[0][0], out[0][1], out[0][2]}, {out[1][0], out[1][1], out[1][2]}, {out[2][0], out[2][1], out[2][2]}};
    const CryVec lean{drawnEye.x - cleanEye.x, drawnEye.y - cleanEye.y, drawnEye.z - cleanEye.z};
    const double along = Dot(lean, w.f), right = Dot(lean, w.r) / tanRatio, up = Dot(lean, w.u) / tanRatio;
    const auto at = [&](float CryVec::*k) { return static_cast<float>(cleanEye.*k + along * w.f.*k + right * w.r.*k + up * w.u.*k); };
    ViewMatrix(CryVec{at(&CryVec::x), at(&CryVec::y), at(&CryVec::z)}, w, m);
}

}  // namespace uht::cry1::weapon
