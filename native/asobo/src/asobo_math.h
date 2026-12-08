// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of the Asobo engine's camera, with no game in it.
//
// A camera's world matrix is row-major, rows right, up, forward and the eye,
// in metres with Y up. Its look-at builder takes right as forward x up, so a
// camera looking down +Z has its right along -X: a right-handed world. The
// shared frame (view_types.h: X forward, Y right, Z up, centimetres) is that
// world turned and mirrored: shared = (z, -x, y). The view matrix the
// renderer draws with is the world matrix's inverse.
namespace uht::asobo {

constexpr double kDeg = kPi / 180.0;

using namespace ::uht::vec;

// The game's world to the shared frame's, and back; directions and points alike.
inline V3 ToShared(const V3& g) { return {g.z, -g.x, g.y}; }
inline V3 FromShared(const V3& s) { return {-s.y, s.z, s.x}; }

// A camera as its world matrix keeps it.
struct View {
    V3 right, up, forward, eye;
};

// The view in a row-major world matrix (16 floats), or nothing when its rows
// are not three near-unit, near-orthogonal axes and a finite eye: then it is
// not a camera's.
inline std::optional<View> ReadView(const float* m) {
    View v;
    V3* rows[4] = {&v.right, &v.up, &v.forward, &v.eye};
    for (int r = 0; r < 4; ++r) *rows[r] = {m[r * 4], m[r * 4 + 1], m[r * 4 + 2]};
    for (int r = 0; r < 3; ++r) {
        const double n = Length(*rows[r]);
        if (!std::isfinite(n) || std::fabs(n - 1.0) > 0.05) return std::nullopt;
    }
    if (!std::isfinite(v.eye.x) || !std::isfinite(v.eye.y) || !std::isfinite(v.eye.z)) return std::nullopt;
    constexpr double kMaxDot = 0.05;
    if (std::fabs(Dot(v.right, v.up)) > kMaxDot || std::fabs(Dot(v.right, v.forward)) > kMaxDot || std::fabs(Dot(v.up, v.forward)) > kMaxDot)
        return std::nullopt;
    return v;
}

inline void WriteView(const View& v, float* m) {
    const V3* rows[4] = {&v.right, &v.up, &v.forward, &v.eye};
    for (int r = 0; r < 4; ++r) {
        m[r * 4] = static_cast<float>(rows[r]->x);
        m[r * 4 + 1] = static_cast<float>(rows[r]->y);
        m[r * 4 + 2] = static_cast<float>(rows[r]->z);
        m[r * 4 + 3] = r == 3 ? 1.0f : 0.0f;
    }
}

// The view as the shared frame's eye (cm) and rotation.
inline void ToShared(const View& v, Vec3& eye, Rot& rot) {
    const V3 f = ToShared(v.forward), r = ToShared(v.right), u = ToShared(v.up);
    const ::cameraunlock::unreal::FRotator turned =
        ::cameraunlock::unreal::RotatorFromAxes({f.x, f.y, f.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z});
    rot = {turned.Pitch, turned.Yaw, turned.Roll};
    const V3 p = Scale(ToShared(v.eye), kCmPerMetre);
    eye = {p.x, p.y, p.z};
}

// The view at the shared frame's eye and rotation.
inline View FromShared(const Vec3& eye, const Rot& rot) {
    ::cameraunlock::unreal::FVector forward, right, up;
    ::cameraunlock::unreal::AxesFromRotator({rot.pitch, rot.yaw, rot.roll}, forward, right, up);
    const V3 f{forward.X, forward.Y, forward.Z}, r{right.X, right.Y, right.Z}, u{up.X, up.Y, up.Z};
    View v;
    v.right = FromShared(r);
    v.up = FromShared(u);
    v.forward = FromShared(f);
    v.eye = FromShared(Scale({eye.x, eye.y, eye.z}, 1.0 / kCmPerMetre));
    return v;
}

}  // namespace uht::asobo
