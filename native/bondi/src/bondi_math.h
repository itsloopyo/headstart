// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstring>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// L.A. Noire's frame and the shared one (view_types.h). The world is in
// metres, Y up: a camera's world matrix is four rows of four floats, right,
// up, forward and the position, with forward = right x up
// (la-noire-headtracking's notes, the render camera at +0x90). The owner
// found in game that the head turns and rolls the view the way
// la-noire-headtracking's ApplyHead (src/camera_hook.cpp:182-191) does, which
// is the mirror of a frame whose right row is drawn on the screen's right
// (owner, 2026-11-23: "Invert yaw and roll, the mod was right"). So the game's
// x is the shared frame's left: (x, y, z) goes to (z, -x, y), which mirrors
// yaw, roll and the sideways lean together and leaves pitch. The reticle does
// not lean on this, since it projects through the engine's own matrices, and
// its first line in the log names which side of the view the right row is on.
namespace uht::bondi {

constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

using namespace ::uht::vec;

inline Vec3 ToSharedPoint(const V3& g) { return {g.z * kCmPerMetre, -g.x * kCmPerMetre, g.y * kCmPerMetre}; }
inline V3 FromSharedPoint(const Vec3& s) { return {-s.y / kCmPerMetre, s.z / kCmPerMetre, s.x / kCmPerMetre}; }
inline Vec3 ToSharedDirection(const V3& g) { return {g.z, -g.x, g.y}; }
inline V3 FromSharedDirection(const Vec3& s) { return {-s.y, s.z, s.x}; }

// A camera's world matrix: its three axes and its position.
struct Transform {
    V3 right, up, forward, position;
};

// The world matrix at `m`, sixteen floats, rows right, up, forward, position.
inline Transform ReadWorld(const float* m) {
    return {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}, {m[12], m[13], m[14]}};
}

// Writes the three axes and the position into the world matrix at `m`, leaving
// each row's fourth float as it was.
inline void WriteWorld(const Transform& t, float* m) {
    const V3* rows[4] = {&t.right, &t.up, &t.forward, &t.position};
    for (int i = 0; i < 4; ++i) {
        m[4 * i + 0] = static_cast<float>(rows[i]->x);
        m[4 * i + 1] = static_cast<float>(rows[i]->y);
        m[4 * i + 2] = static_cast<float>(rows[i]->z);
    }
}

// Unit axes at right angles with forward = right x up: a camera this code can
// turn and give back without changing what it does not mean to.
inline bool Orthonormal(const Transform& t) {
    if (!Finite(t.right) || !Finite(t.up) || !Finite(t.forward) || !Finite(t.position)) return false;
    const auto unit = [](const V3& v) { return std::fabs(Length(v) - 1) < 1e-3; };
    if (!unit(t.right) || !unit(t.up) || !unit(t.forward)) return false;
    if (std::fabs(Dot(t.right, t.up)) > 1e-3 || std::fabs(Dot(t.up, t.forward)) > 1e-3 || std::fabs(Dot(t.forward, t.right)) > 1e-3)
        return false;
    return Dot(Cross(t.right, t.up), t.forward) > 0.99;
}

namespace cu = ::cameraunlock::unreal;

// The camera's view in the shared frame: its position in cm and its rotation.
// The shared right is the game's right row mirrored: the negated row.
inline void ToShared(const Transform& t, Vec3& location, Rot& rotation) {
    const Vec3 f = ToSharedDirection(t.forward), r = ToSharedDirection(Scale(t.right, -1)), u = ToSharedDirection(t.up);
    location = ToSharedPoint(t.position);
    // The rotation whose columns are forward, right and up, as a quaternion.
    const double r00 = f.x, r01 = r.x, r02 = u.x;
    const double r10 = f.y, r11 = r.y, r12 = u.y;
    const double r20 = f.z, r21 = r.z, r22 = u.z;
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

inline Transform FromShared(const Vec3& location, const Rot& rotation) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector r = cu::QuatRotateVec(q, {0, 1, 0});
    const cu::FVector u = cu::QuatRotateVec(q, {0, 0, 1});
    return {Scale(FromSharedDirection({r.X, r.Y, r.Z}), -1), FromSharedDirection({u.X, u.Y, u.Z}), FromSharedDirection({f.X, f.Y, f.Z}),
            FromSharedPoint(location)};
}

// The point `p` carried round `eye` as far as the drawn camera is turned from
// the clean one: what was ahead of the clean view is ahead of the drawn one.
inline V3 TurnedAsDrawn(const Transform& clean, const Transform& drawn, const V3& eye, const V3& p) {
    const V3 d = Sub(p, eye);
    return Add(eye, Add(Add(Scale(drawn.right, Dot(d, clean.right)), Scale(drawn.up, Dot(d, clean.up))), Scale(drawn.forward, Dot(d, clean.forward))));
}

// The point `p` carried round `pivot` by the turn from the clean camera to
// the drawn one, scaled by `multiplier` about the same axis: where a carried
// light aims to lead the eyes (core effects/follow_turn.h).
inline V3 TurnedLit(const Transform& clean, const Transform& drawn, const V3& pivot, const V3& p, double multiplier) {
    const auto rows = [](const Transform& t, float (*out)[4]) {
        const V3* axes[3] = {&t.right, &t.up, &t.forward};
        for (int i = 0; i < 3; ++i) {
            out[i][0] = static_cast<float>(axes[i]->x);
            out[i][1] = static_cast<float>(axes[i]->y);
            out[i][2] = static_cast<float>(axes[i]->z);
            out[i][3] = 0;
        }
    };
    float c[3][4], d[3][4];
    rows(clean, c);
    rows(drawn, d);
    const V3 v = Sub(p, pivot);
    // CarryTurn turns three rows; the point is the first, the others are spare.
    float carried[3][4] = {{static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z), 0}};
    ::cameraunlock::effects::CarryTurn(carried, c, d, multiplier);
    return Add(pivot, {carried[0][0], carried[0][1], carried[0][2]});
}

// How far the drawn camera faces from the clean one, in degrees.
inline double TurnDeg(const Transform& clean, const Transform& drawn) {
    const double c = Dot(clean.forward, drawn.forward);
    return std::acos(c > 1 ? 1 : c < -1 ? -1 : c) * kRadToDeg;
}

// An actor's world rows facing `forward` flattened onto the ground, upright,
// with right = up x forward as the game keeps its actors' (read off the
// player's rows, 2026-11-23); false when `forward` is too near straight up or
// down to give a facing. The position is left as it was.
inline bool FacingBody(const V3& forward, Transform& body) {
    const double len = std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (!(len > 0.1)) return false;
    body.forward = {forward.x / len, 0, forward.z / len};
    body.up = {0, 1, 0};
    body.right = Cross(body.up, body.forward);
    return true;
}

// The camera's field of view is horizontal, in radians, and the projection's
// vertical is that over the aspect: proj11 = 1 / tan(fov / (2 * aspect)) in every
// gameplay camera measured (la-noire-headtracking src/camera_hook.cpp:347-351).
inline double VerticalDeg(double horizontalRad, double aspect) { return horizontalRad / aspect * kRadToDeg; }
inline double HorizontalRad(double verticalDeg, double aspect) { return verticalDeg * kDegToRad * aspect; }

// The point `p` (w = 1) through the 4x4 `m`: as a row vector times m, or m
// times a column vector.
inline void Through(const float* m, const double p[4], bool rows, double out[4]) {
    for (int j = 0; j < 4; ++j) {
        out[j] = 0;
        for (int i = 0; i < 4; ++i) out[j] += p[i] * (rows ? m[i * 4 + j] : m[j * 4 + i]);
    }
}

// How far `point` is drawn from the middle of a width x height screen, right
// and down. False when it is not ahead of the drawn eye.
inline bool ScreenOffset(const float* view, const float* projection, const V3& at, bool rows, int width, int height, double& dx, double& dy) {
    const double point[4] = {at.x, at.y, at.z, 1};
    double seen[4], clip[4];
    Through(view, point, rows, seen);
    Through(projection, seen, rows, clip);
    if (clip[3] <= 1e-6) return false;
    dx = clip[0] / clip[3] * 0.5 * width;
    dy = -clip[1] / clip[3] * 0.5 * height;
    return true;
}

}  // namespace uht::bondi
