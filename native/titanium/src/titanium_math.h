// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of a pure3d::Camera, with no game in it.
//
// The camera keeps its world matrix as four rows of four floats, Direct3D's
// row-vector way round: the camera's right, up and ahead in the world, then
// its eye with a 1. Its view is the inverse of that, kept the same way. The
// world is in metres with Y up; X right, Y up and Z ahead is left-handed, as
// the shared frame (view_types.h) is, so the axes go across as a turn of the
// three (Z to X, X to Y, Y to Z) with no sign changed.
namespace uht::titanium {

namespace cu = ::cameraunlock::unreal;

// A matrix whose 3x3 is further than this from a rotation is not taken for a camera.
inline constexpr double kMostSkew = 0.02;

using namespace ::uht::vec;

inline V3 Normalized(const V3& a) {
    const double n = Length(a);
    return n > 0 ? a * (1.0 / n) : a;
}

// A camera's place: its axes and eye in the world.
struct Frame {
    V3 right, up, ahead, eye;
};

// The 16 floats of a world matrix as a frame, and back. The fourth column
// (0, 0, 0, 1) is not read; it is written as Direct3D keeps it.
inline Frame FromWorld(const float (&m)[16]) {
    return {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}, {m[12], m[13], m[14]}};
}
inline void ToWorld(const Frame& f, float (&m)[16]) {
    const V3 rows[4] = {f.right, f.up, f.ahead, f.eye};
    for (int r = 0; r < 4; ++r) {
        m[r * 4 + 0] = static_cast<float>(rows[r].x);
        m[r * 4 + 1] = static_cast<float>(rows[r].y);
        m[r * 4 + 2] = static_cast<float>(rows[r].z);
        m[r * 4 + 3] = r == 3 ? 1.0f : 0.0f;
    }
}
// The view the engine keeps beside the world matrix: the world matrix's
// inverse, a point's row vector times it giving the point in the camera's axes.
inline void ToView(const Frame& f, float (&m)[16]) {
    const V3 cols[3] = {f.right, f.up, f.ahead};
    for (int c = 0; c < 3; ++c) {
        m[0 * 4 + c] = static_cast<float>(cols[c].x);
        m[1 * 4 + c] = static_cast<float>(cols[c].y);
        m[2 * 4 + c] = static_cast<float>(cols[c].z);
        m[3 * 4 + c] = static_cast<float>(-Dot(f.eye, cols[c]));
    }
    m[3] = m[7] = m[11] = 0.0f;
    m[15] = 1.0f;
}

// How far the frame's axes are from a left-handed rotation: the worst unit
// length or right angle error, or 2 when the axes are right-handed.
inline double FrameError(const Frame& f) {
    if (Dot(f.right, Cross(f.up, f.ahead)) < 0) return 2;
    double e = 0;
    for (const V3* v : {&f.right, &f.up, &f.ahead}) e = std::fmax(e, std::fabs(Length(*v) - 1));
    e = std::fmax(e, std::fabs(Dot(f.right, f.up)));
    e = std::fmax(e, std::fabs(Dot(f.right, f.ahead)));
    e = std::fmax(e, std::fabs(Dot(f.up, f.ahead)));
    return e;
}

inline cu::FVector ToSharedDir(const V3& v) { return {v.z, v.x, v.y}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {v.Y, v.Z, v.X}; }
inline Vec3 ToSharedPoint(const V3& p) { return {p.z * kCmPerMetre, p.x * kCmPerMetre, p.y * kCmPerMetre}; }
inline V3 FromSharedPoint(const Vec3& p) { return {p.y / kCmPerMetre, p.z / kCmPerMetre, p.x / kCmPerMetre}; }

// A camera as the shared frame.
inline void ToShared(const Frame& f, Vec3& eye, Rot& view) {
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(f.ahead), ToSharedDir(f.right), ToSharedDir(f.up)));
    view = {r.Pitch, r.Yaw, r.Roll};
    eye = ToSharedPoint(f.eye);
}

// The way back.
inline Frame FromShared(const Vec3& eye, const Rot& view) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    Frame f;
    f.ahead = FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}));
    f.right = FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0}));
    f.up = FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1}));
    f.eye = FromSharedPoint(eye);
    return f;
}

// `b` moved as `posed` is moved from `clean`: the same turn and shift in the
// world, for a second camera the game hands over beside the first.
inline Frame MovedAlike(const Frame& clean, const Frame& posed, const Frame& b) {
    // A world vector's coordinates in clean's axes, then the same coordinates in posed's.
    const auto turn = [&](const V3& v) { return posed.right * Dot(v, clean.right) + posed.up * Dot(v, clean.up) + posed.ahead * Dot(v, clean.ahead); };
    return {turn(b.right), turn(b.up), turn(b.ahead), posed.eye + turn(b.eye - clean.eye)};
}

// A point on the screen as the HUD places it: 0 to 1 across from the left
// and down from the top of the whole screen.
struct ScreenPoint {
    double x = 0, y = 0;
};

// A lens: the tangents of half its view across and down.
struct Tangents {
    double across = 0, down = 0;
};

// Where the direction through `at` on `clean`'s screen, seen through
// `cleanLens`, shows on `posed`'s through `drawnLens` (pure3d::Camera's
// projection: x over z, over the tangent, then halved). The eyes' shift
// between the two frames is not counted, which is right for a point far
// beyond it. Nothing when the direction is not ahead of `posed`.
inline std::optional<ScreenPoint> Reprojected(const Frame& clean, const Tangents& cleanLens, const Frame& posed, const Tangents& drawnLens,
                                              const ScreenPoint& at) {
    const V3 dir = clean.right * ((at.x - 0.5) * 2 * cleanLens.across) + clean.up * ((0.5 - at.y) * 2 * cleanLens.down) + clean.ahead;
    const double ahead = Dot(dir, posed.ahead);
    if (!(ahead > 1e-6)) return std::nullopt;
    return ScreenPoint{0.5 + Dot(dir, posed.right) / ahead / (2 * drawnLens.across), 0.5 - Dot(dir, posed.up) / ahead / (2 * drawnLens.down)};
}

}  // namespace uht::titanium
