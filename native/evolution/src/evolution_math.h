// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The Evolution engine's camera frame, and the one conversion to and from the
// shared frame (view_types.h). The camera's projection is Direct3D's
// left-handed one (the camera's projection builder in The Darkness II puts
// 1/tan(fov/2) on the vertical axis and far/(far-near) on z), so its view
// looks down +z with +x right and +y up; the camera entity's world matrix
// holds those three axes as its rows, in metres. The world's own axes follow
// the same hand: x right, y up, z forward of a camera at rest.
namespace uht::evolution {

using namespace ::uht::vec;

struct Basis {
    V3 right, up, forward;
};

inline double Deg(double r) { return r * 180.0 / kPi; }
inline double Rad(double d) { return d * kPi / 180.0; }

// Engine world (x right, y up, z forward) to shared (x forward, y right, z up).
inline Vec3 ToSharedDir(V3 e) { return {e.z, e.x, e.y}; }
inline V3 FromSharedDir(Vec3 s) { return {s.y, s.z, s.x}; }

// The shared rotation of a basis, taken as yaw, then pitch, then roll.
inline Rot RotOf(const Basis& b) {
    const Vec3 f = ToSharedDir(b.forward), r = ToSharedDir(b.right), u = ToSharedDir(b.up);
    Rot out;
    out.pitch = Deg(std::asin(std::fmax(-1.0, std::fmin(1.0, f.z))));
    out.yaw = Deg(std::atan2(f.y, f.x));
    out.roll = Deg(std::atan2(-r.z, u.z));
    return out;
}

// The basis of a shared rotation, composed yaw, then pitch, then roll.
inline Basis BasisOf(const Rot& rot) {
    const double sp = std::sin(Rad(rot.pitch)), cp = std::cos(Rad(rot.pitch));
    const double sy = std::sin(Rad(rot.yaw)), cy = std::cos(Rad(rot.yaw));
    const double sr = std::sin(Rad(rot.roll)), cr = std::cos(Rad(rot.roll));
    const Vec3 x{cp * cy, cp * sy, sp};
    const Vec3 y{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp};
    const Vec3 z{-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp};
    return {FromSharedDir(y), FromSharedDir(z), FromSharedDir(x)};
}

inline Vec3 ToSharedPoint(V3 e) { return ToSharedDir(e * kCmPerMetre); }
inline V3 FromSharedPoint(Vec3 s) { return FromSharedDir(s) * (1.0 / kCmPerMetre); }

// The row-vector view matrix of an eye with this basis: the inverse of its
// world matrix, row by row, as the camera stores it.
inline void ViewMatrix(const Basis& b, V3 eye, float out[16]) {
    const V3 axes[3] = {b.right, b.up, b.forward};
    for (int i = 0; i < 3; ++i) {
        out[i * 4 + 0] = static_cast<float>(i == 0 ? axes[0].x : i == 1 ? axes[0].y : axes[0].z);
        out[i * 4 + 1] = static_cast<float>(i == 0 ? axes[1].x : i == 1 ? axes[1].y : axes[1].z);
        out[i * 4 + 2] = static_cast<float>(i == 0 ? axes[2].x : i == 1 ? axes[2].y : axes[2].z);
        out[i * 4 + 3] = 0;
    }
    out[12] = static_cast<float>(-Dot(eye, b.right));
    out[13] = static_cast<float>(-Dot(eye, b.up));
    out[14] = static_cast<float>(-Dot(eye, b.forward));
    out[15] = 1;
}

// Where direction `d` shows on a view with basis `b`: -1 to 1 across the
// picture, x right and y up, for half-angle tangents `tanX` and `tanY`. A
// direction near or behind the view's side planes goes to the picture's edge
// on its side, and one straight behind to the centre.
struct Ndc {
    double x = 0, y = 0;
};
inline Ndc Project(V3 d, const Basis& b, double tanX, double tanY) {
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](V3 v) { return ::cameraunlock::unreal::FVector{v.x, v.y, v.z}; };
    constexpr double kNearSide = 0.05;
    const std::optional<rendering::NdcPoint> p = rendering::ProjectOffsetToNdcEdgePinned(
        vec(d), {vec(b.forward), vec(b.right), vec(b.up)}, tanX, tanY, {{kNearSide, 0}, rendering::EdgeDirection::Ndc, true, 0});
    if (!p) return {};
    return {p->x, p->y};
}

// The move, in a Flash movie's stage units, that takes a clip from the
// picture's centre to (`ndcX`, `ndcY`) (right and up, -1 to 1). The game's
// FlashInstanceImpl ProjectPosition maps the picture onto the stage linearly,
// by the screen size and the stage scale, with stage y growing down.
struct StageOffset {
    double x = 0, y = 0;
};
inline StageOffset ToStage(double ndcX, double ndcY, int width, int height, double scaleX, double scaleY) {
    return {ndcX * 0.5 * width * scaleX, -ndcY * 0.5 * height * scaleY};
}

}  // namespace uht::evolution
