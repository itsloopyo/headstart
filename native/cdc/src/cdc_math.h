// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of the cdc engine's camera (Deus Ex: Human Revolution), with
// no game in it.
//
// A camera's world transform is sixteen floats in four rows: the camera's
// right, down and forward axes, then its position, in world units
// (deus-ex-human-revolution-headtracking src/camera_hook.cpp:94-112). The
// world is right-handed with +Z up. The shared frame (view_types.h: X
// forward, Y right, Z up) is left-handed, so it is the world with Y mirrored:
// a camera's forward, right and up (minus down) carry over with their Y
// negated, and its position the same, in centimetres.
namespace uht::cdc {

constexpr double kDeg = kPi / 180.0;

using namespace ::uht::vec;

// A world transform as its axes (unit), the length each row had, and its position.
struct Transform {
    V3 right, down, forward, position;
    double scale[3] = {1, 1, 1};
};

inline V3 Row(const float* m, int r) { return {m[r * 4], m[r * 4 + 1], m[r * 4 + 2]}; }

// The transform in `m`, or nothing when its rows are not three near-unit,
// near-orthogonal axes and a finite position: then it is not a camera's.
inline std::optional<Transform> ReadTransform(const float* m) {
    Transform t;
    V3* axes[3] = {&t.right, &t.down, &t.forward};
    for (int r = 0; r < 3; ++r) {
        const V3 v = Row(m, r);
        const double n = Length(v);
        if (!std::isfinite(n) || n < 1e-3 || n > 1e3) return std::nullopt;
        *axes[r] = Scale(v, 1.0 / n);
        t.scale[r] = n;
    }
    t.position = Row(m, 3);
    if (!std::isfinite(t.position.x) || !std::isfinite(t.position.y) || !std::isfinite(t.position.z)) return std::nullopt;
    constexpr double kMaxDot = 0.05;
    if (std::fabs(Dot(t.right, t.down)) > kMaxDot || std::fabs(Dot(t.right, t.forward)) > kMaxDot || std::fabs(Dot(t.down, t.forward)) > kMaxDot)
        return std::nullopt;
    return t;
}

// The transform's axes and position written back over `m`, each row at the
// length it had; the fourth column (the w the game keeps there) is left alone.
inline void WriteTransform(const Transform& t, float* m) {
    const V3* axes[4] = {&t.right, &t.down, &t.forward, &t.position};
    for (int r = 0; r < 4; ++r) {
        const double s = r < 3 ? t.scale[r] : 1.0;
        m[r * 4] = static_cast<float>(axes[r]->x * s);
        m[r * 4 + 1] = static_cast<float>(axes[r]->y * s);
        m[r * 4 + 2] = static_cast<float>(axes[r]->z * s);
    }
}

inline V3 Mirror(const V3& v) { return {v.x, -v.y, v.z}; }

// The transform as the shared frame's eye (cm) and view, at `unitsPerMetre`.
inline void ToShared(const Transform& t, double unitsPerMetre, Vec3& eye, Rot& view) {
    const V3 f = Mirror(t.forward), r = Mirror(t.right), u = Mirror(Scale(t.down, -1));
    const ::cameraunlock::unreal::FRotator turned =
        ::cameraunlock::unreal::RotatorFromAxes({f.x, f.y, f.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z});
    view = {turned.Pitch, turned.Yaw, turned.Roll};
    const V3 p = Scale(Mirror(t.position), kCmPerMetre / unitsPerMetre);
    eye = {p.x, p.y, p.z};
}

// `t` turned and moved to the shared frame's eye and view; its row lengths kept.
inline Transform FromShared(const Transform& t, double unitsPerMetre, const Vec3& eye, const Rot& view) {
    ::cameraunlock::unreal::FVector forward, right, up;
    ::cameraunlock::unreal::AxesFromRotator({view.pitch, view.yaw, view.roll}, forward, right, up);
    const V3 f{forward.X, forward.Y, forward.Z}, r{right.X, right.Y, right.Z}, u{up.X, up.Y, up.Z};
    Transform out = t;
    out.forward = Mirror(f);
    out.right = Mirror(r);
    out.down = Scale(Mirror(u), -1);
    out.position = Scale(Mirror({eye.x, eye.y, eye.z}), unitsPerMetre / kCmPerMetre);
    return out;
}

// Where the world point `p` falls in the picture drawn from `view`, as the
// offset from the screen's centre in fractions of its width and height (x
// right, y down), for a frame `tanHalfY` tall at `aspect`. Nothing when the
// point is behind the eye or too near it (the projection the game's own
// world-to-screen makes: deus-ex-human-revolution-headtracking
// src/reticle_hook.cpp ProjectWithBasis, checked against the engine's there).
struct ScreenOffset {
    double x = 0, y = 0;
};
inline std::optional<ScreenOffset> Project(const Transform& view, const V3& p, double tanHalfY, double aspect) {
    const V3 d = Sub(p, view.position);
    const double fwd = Dot(d, view.forward);
    if (!(fwd > 1.0) || !(tanHalfY > 0) || !(aspect > 0)) return std::nullopt;
    return ScreenOffset{Dot(d, view.right) / fwd / (2 * tanHalfY * aspect), Dot(d, view.down) / fwd / (2 * tanHalfY)};
}

// The horizontal field of view, degrees, of a frame tan(vertical / 2) = `tanHalfY` tall at `aspect`.
inline double HorizontalFovDeg(double tanHalfY, double aspect) { return 2.0 * std::atan(tanHalfY * aspect) / kDeg; }

}  // namespace uht::cdc
