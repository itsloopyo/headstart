// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of the IW engine's view, with no game in it.
//
// A view is an origin and three axes, forward, left and up, in a right-handed
// world with +Z up (the refdef's vieworg and viewaxis, which the renderer
// draws from). The shared frame (view_types.h: X forward, Y right, Z up) is
// that world with Y mirrored, so forward and up carry over with their Y
// negated and the right is the mirrored left, negated. World units are
// inches: kCmPerUnit.
namespace uht::iw {

constexpr double kDeg = kPi / 180.0;
constexpr double kCmPerUnit = 2.54;

using namespace ::uht::vec;

inline V3 Mirror(const V3& v) { return {v.x, -v.y, v.z}; }

// A view as the renderer reads it: origin, then forward, left and up.
struct View {
    V3 origin, forward, left, up;
};

// The view in `origin` (3 floats) and `axis` (9 floats, rows forward, left,
// up), or nothing when the axes are not three near-unit, near-orthogonal
// vectors and a finite origin: then it is not a view.
inline std::optional<View> ReadView(const float* origin, const float* axis) {
    View v;
    v.origin = {origin[0], origin[1], origin[2]};
    V3* axes[3] = {&v.forward, &v.left, &v.up};
    for (int r = 0; r < 3; ++r) {
        *axes[r] = {axis[r * 3], axis[r * 3 + 1], axis[r * 3 + 2]};
        const double n = Length(*axes[r]);
        if (!std::isfinite(n) || std::fabs(n - 1.0) > 0.05) return std::nullopt;
    }
    if (!std::isfinite(v.origin.x) || !std::isfinite(v.origin.y) || !std::isfinite(v.origin.z)) return std::nullopt;
    constexpr double kMaxDot = 0.05;
    if (std::fabs(Dot(v.forward, v.left)) > kMaxDot || std::fabs(Dot(v.forward, v.up)) > kMaxDot || std::fabs(Dot(v.left, v.up)) > kMaxDot)
        return std::nullopt;
    return v;
}

inline void WriteView(const View& v, float* origin, float* axis) {
    origin[0] = static_cast<float>(v.origin.x);
    origin[1] = static_cast<float>(v.origin.y);
    origin[2] = static_cast<float>(v.origin.z);
    const V3* axes[3] = {&v.forward, &v.left, &v.up};
    for (int r = 0; r < 3; ++r) {
        axis[r * 3] = static_cast<float>(axes[r]->x);
        axis[r * 3 + 1] = static_cast<float>(axes[r]->y);
        axis[r * 3 + 2] = static_cast<float>(axes[r]->z);
    }
}

// The view as the shared frame's eye (cm) and rotation.
inline void ToShared(const View& v, Vec3& eye, Rot& rot) {
    const V3 f = Mirror(v.forward), r = Scale(Mirror(v.left), -1), u = Mirror(v.up);
    const ::cameraunlock::unreal::FRotator turned =
        ::cameraunlock::unreal::RotatorFromAxes({f.x, f.y, f.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z});
    rot = {turned.Pitch, turned.Yaw, turned.Roll};
    const V3 p = Scale(Mirror(v.origin), kCmPerUnit);
    eye = {p.x, p.y, p.z};
}

// The view at the shared frame's eye and rotation.
inline View FromShared(const Vec3& eye, const Rot& rot) {
    ::cameraunlock::unreal::FVector forward, right, up;
    ::cameraunlock::unreal::AxesFromRotator({rot.pitch, rot.yaw, rot.roll}, forward, right, up);
    const V3 f{forward.X, forward.Y, forward.Z}, r{right.X, right.Y, right.Z}, u{up.X, up.Y, up.Z};
    View v;
    v.forward = Mirror(f);
    v.left = Scale(Mirror(r), -1);
    v.up = Mirror(u);
    v.origin = Scale(Mirror({eye.x, eye.y, eye.z}), 1.0 / kCmPerUnit);
    return v;
}

// Where the world point `p` falls in the picture drawn from `view`, as the
// offset from the screen's centre in fractions of its width and height (x
// right, y down), for a frame drawn at tan(half the horizontal FOV) `tanX` and
// of the vertical `tanY` (the refdef's own pair). Nothing when the point is
// behind the eye or within a unit of its plane.
struct ScreenOffset {
    double x = 0, y = 0;
};
inline std::optional<ScreenOffset> Project(const View& view, const V3& p, double tanX, double tanY) {
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](const V3& v) { return ::cameraunlock::unreal::FVector{v.x, v.y, v.z}; };
    const std::optional<rendering::NdcPoint> ndc = rendering::ProjectPointToNdc(
        vec(p), vec(view.origin), {vec(view.forward), vec(Scale(view.left, -1)), vec(view.up)}, tanX, tanY, {1.0, 0});
    if (!ndc) return std::nullopt;
    return ScreenOffset{ndc->x / 2, -ndc->y / 2};
}

}  // namespace uht::iw
