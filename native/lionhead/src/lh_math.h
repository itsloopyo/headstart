// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "vec3.h"
#include "view_types.h"

// The arithmetic of Black & White's camera, with no game in it.
//
// The game keeps its view as 4x3 row vectors (p_view = p_world * V): column 0
// of the basis rows is the camera's right in the world, column 1 its up and
// column 2 its forward, and row 3 is -eye on each. View space is Direct3D's
// (x right, y up, z into the screen) and the world is Y up with the same
// handedness, so the world goes into the shared frame (view_types.h) as
// (z, x, y): forward, right, up.
namespace uht::lionhead {

namespace cu = ::cameraunlock::unreal;

// A god's eye moves 40 units for a metre of lean when the camera is as far
// from what it looks at as it was on the first frame drawn
// (black-and-white-headtracking src/config.h:23, set by eye in the game). The
// shared frame takes the eye at this scale; the lean is scaled for the zoom.
constexpr double kCmPerUnit = 100.0 / 40.0;

using namespace ::uht::vec;

// A camera's eye and axes in the world, in game units.
struct Axes {
    V3 right, up, forward;
};

inline Axes AxesOf(const float* view) {
    return {{view[0], view[3], view[6]}, {view[1], view[4], view[7]}, {view[2], view[5], view[8]}};
}

// The view the game's builders make from these axes and this eye.
inline void ViewOf(const Axes& a, const V3& eye, float* out) {
    const V3 cols[3] = {a.right, a.up, a.forward};
    for (int c = 0; c < 3; ++c) {
        out[0 * 3 + c] = static_cast<float>(cols[c].x);
        out[1 * 3 + c] = static_cast<float>(cols[c].y);
        out[2 * 3 + c] = static_cast<float>(cols[c].z);
        out[3 * 3 + c] = static_cast<float>(-Dot(eye, cols[c]));
    }
}

// The axes' determinant: +1 for the game's own handedness.
inline double Handedness(const Axes& a) {
    const V3& r = a.right;
    const V3& u = a.up;
    const V3& f = a.forward;
    return r.x * (u.y * f.z - u.z * f.y) - r.y * (u.x * f.z - u.z * f.x) + r.z * (u.x * f.y - u.y * f.x);
}

inline cu::FVector ToSharedDir(const V3& v) { return {v.z, v.x, v.y}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {v.Y, v.Z, v.X}; }

// The camera as the shared frame: centimetres, `cmPerUnit` to the game unit.
inline void ToShared(const Axes& a, const V3& eye, double cmPerUnit, Vec3& location, Rot& rotation) {
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(a.forward), ToSharedDir(a.right), ToSharedDir(a.up)));
    rotation = {r.Pitch, r.Yaw, r.Roll};
    const cu::FVector e = ToSharedDir(eye);
    location = {e.X * cmPerUnit, e.Y * cmPerUnit, e.Z * cmPerUnit};
}

inline Axes AxesFromShared(const Rot& rotation) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    return {FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0})), FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1})),
            FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}))};
}

// A shared-frame offset in centimetres as a world offset, `unitsPerCm` to the centimetre.
inline V3 WorldOffset(const Vec3& cm, double unitsPerCm) { return FromSharedDir({cm.x, cm.y, cm.z}) * unitsPerCm; }

// A view as the renderer keeps it: the x and y columns scaled by the projection.
inline void ScaledOf(const float* view, float scaleX, float scaleY, float* scaled) {
    for (int row = 0; row < 4; ++row) {
        scaled[row * 3 + 0] = view[row * 3 + 0] * scaleX;
        scaled[row * 3 + 1] = view[row * 3 + 1] * scaleY;
        scaled[row * 3 + 2] = view[row * 3 + 2];
    }
}

// The screen's half size in pixels, the near plane's half size and the near
// plane, as the game's screen-to-world ray reads them.
struct Screen {
    double halfX = 0, halfY = 0, nearHalfX = 0, nearHalfY = 0, nearPlane = 0;
};

// Where a screen point of one view shows on another's screen from the same
// eye, given how the game turns a pixel into a view ray: ((p.x - halfX) *
// nearHalfX / halfX, (halfY - p.y) * nearHalfY / halfY, near). False when that
// direction is not in front of the other view.
inline bool OnScreenOf(const Screen& s, const Axes& from, const Axes& to, double px, double py, double& outX, double& outY) {
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](const V3& v) { return ::cameraunlock::unreal::FVector{v.x, v.y, v.z}; };
    const auto frame = [&](const Axes& a) {
        return rendering::ViewFrame{{}, {vec(a.forward), vec(a.right), vec(a.up)}, s.nearHalfX / s.nearPlane, s.nearHalfY / s.nearPlane};
    };
    const std::optional<rendering::NdcPoint> ndc = rendering::ReprojectNdc(
        {(px - s.halfX) / s.halfX, (s.halfY - py) / s.halfY}, frame(from), frame(to), std::nullopt, {0, 1e-6});
    if (!ndc) return false;
    outX = s.halfX + ndc->x * s.halfX;
    outY = s.halfY - ndc->y * s.halfY;
    return true;
}

}  // namespace uht::lionhead
