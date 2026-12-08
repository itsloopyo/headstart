// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of a Decima camera's transform, with no game in it.
//
// A WorldTransform is a position in metres (three doubles) and a RotMatrix of
// three float columns: right, forward and up, in a world with Z up. The
// game's function giving an entity's rotation takes the heading and pitch
// from the second column (pitch the arcsine of its z) and the roll from the
// third, and CameraEntity's frustum builder hands its right as forward x up,
// the first column (ds.exe, Steam app 1850570, read in the exe file
// 2026-11-17).
// The shared frame (view_types.h: X forward, Y right, Z up, centimetres) is
// that world with X and Y swapped: shared = (y, x, z).
namespace uht::decima {

constexpr double kDeg = kPi / 180.0;

using namespace ::uht::vec;

// The game's world to the shared frame's, and back; directions and points alike.
inline V3 ToShared(const V3& g) { return {g.y, g.x, g.z}; }
inline V3 FromShared(const V3& s) { return {s.y, s.x, s.z}; }

// A WorldTransform as Death Stranding lays it out: a WorldPosition of three
// doubles, then a RotMatrix of three Vec3Pack columns of three floats, 0x3C
// bytes with no padding. Discovery reads the layout from the game's own
// records of those types and refuses a game whose layout is not this.
#pragma pack(push, 4)
struct Transform {
    double position[3];
    float columns[9];
};
#pragma pack(pop)
static_assert(sizeof(Transform) == 0x3C, "a WorldTransform is 0x18 bytes of position and 0x24 of rotation");

struct View {
    V3 right, forward, up, eye;
};

// The view a transform holds, or nothing when its columns are not three
// near-unit, near-orthogonal axes and its eye is not finite: then it is not a
// camera's.
inline std::optional<View> ReadView(const Transform& t) {
    View v;
    V3* cols[3] = {&v.right, &v.forward, &v.up};
    for (int c = 0; c < 3; ++c) *cols[c] = {t.columns[c * 3], t.columns[c * 3 + 1], t.columns[c * 3 + 2]};
    for (int c = 0; c < 3; ++c) {
        const double n = Length(*cols[c]);
        if (!std::isfinite(n) || std::fabs(n - 1.0) > 0.05) return std::nullopt;
    }
    v.eye = {t.position[0], t.position[1], t.position[2]};
    if (!std::isfinite(v.eye.x) || !std::isfinite(v.eye.y) || !std::isfinite(v.eye.z)) return std::nullopt;
    constexpr double kMaxDot = 0.05;
    if (std::fabs(Dot(v.right, v.up)) > kMaxDot || std::fabs(Dot(v.right, v.forward)) > kMaxDot || std::fabs(Dot(v.up, v.forward)) > kMaxDot)
        return std::nullopt;
    return v;
}

inline void WriteView(const View& v, Transform& t) {
    t.position[0] = v.eye.x;
    t.position[1] = v.eye.y;
    t.position[2] = v.eye.z;
    const V3* cols[3] = {&v.right, &v.forward, &v.up};
    for (int c = 0; c < 3; ++c) {
        t.columns[c * 3] = static_cast<float>(cols[c]->x);
        t.columns[c * 3 + 1] = static_cast<float>(cols[c]->y);
        t.columns[c * 3 + 2] = static_cast<float>(cols[c]->z);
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
    v.forward = FromShared(f);
    v.up = FromShared(u);
    v.eye = FromShared(Scale({eye.x, eye.y, eye.z}, 1.0 / kCmPerMetre));
    return v;
}

}  // namespace uht::decima
