// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>

#include "game_math.h"
#include "view_types.h"

// Volition's camera as the shared pose code takes it. The game keeps a
// position in metres and an orientation as three rows, right, up and forward,
// in a world whose y is up; the shared frame is centimetres with X forward,
// Y right and Z up. A Volition (x, y, z) is shared (z, x, y), which keeps
// right, up and forward where they are, so the conversion swaps axes and
// scales, and nothing is mirrored.
namespace uht::volition {

struct V3 {
    float x = 0, y = 0, z = 0;
};

inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Length(V3 a) { return std::sqrt(Dot(a, a)); }

// The rows of a Volition orientation.
struct Basis {
    V3 right, up, forward;
};

constexpr double kDeg = 180.0 / kPi;

inline Vec3 ToSharedPoint(V3 p) { return {p.z * kCmPerMetre, p.x * kCmPerMetre, p.y * kCmPerMetre}; }
inline V3 FromSharedPoint(const Vec3& p) {
    return {static_cast<float>(p.y / kCmPerMetre), static_cast<float>(p.z / kCmPerMetre), static_cast<float>(p.x / kCmPerMetre)};
}

// A shared direction (no scale) in Volition's axes.
inline V3 FromSharedDir(double x, double y, double z) { return {static_cast<float>(y), static_cast<float>(z), static_cast<float>(x)}; }

// Unreal's FRotationMatrix axes for a rotation, in the shared frame.
struct SharedAxes {
    double fx, fy, fz, rx, ry, rz, ux, uy, uz;
};

inline SharedAxes AxesOf(const Rot& r) {
    const double sp = std::sin(r.pitch / kDeg), cp = std::cos(r.pitch / kDeg);
    const double sy = std::sin(r.yaw / kDeg), cy = std::cos(r.yaw / kDeg);
    const double sr = std::sin(r.roll / kDeg), cr = std::cos(r.roll / kDeg);
    SharedAxes a;
    a.fx = cp * cy;
    a.fy = cp * sy;
    a.fz = sp;
    a.rx = sr * sp * cy - cr * sy;
    a.ry = sr * sp * sy + cr * cy;
    a.rz = -sr * cp;
    a.ux = -(cr * sp * cy + sr * sy);
    a.uy = cy * sr - cr * sp * sy;
    a.uz = cr * cp;
    return a;
}

inline Rot ToSharedRotation(const Basis& b) {
    const double fx = b.forward.z, fy = b.forward.x, fz = b.forward.y;
    const double rz = b.right.y, uz = b.up.y;
    Rot r;
    r.yaw = std::atan2(fy, fx) * kDeg;
    r.pitch = std::atan2(fz, std::sqrt(fx * fx + fy * fy)) * kDeg;
    r.roll = std::atan2(-rz, uz) * kDeg;
    return r;
}

inline Basis FromSharedRotation(const Rot& r) {
    const SharedAxes a = AxesOf(r);
    return {FromSharedDir(a.rx, a.ry, a.rz), FromSharedDir(a.ux, a.uy, a.uz), FromSharedDir(a.fx, a.fy, a.fz)};
}

// Whether three rows are a rotation: unit length, at right angles, and
// right x up = forward, the hand the game's own rows have.
inline bool IsRotation(const Basis& b, float tolerance = 0.02f) {
    const auto unit = [&](V3 v) { return std::fabs(Length(v) - 1.0f) < tolerance; };
    if (!unit(b.right) || !unit(b.up) || !unit(b.forward)) return false;
    if (std::fabs(Dot(b.right, b.up)) > tolerance || std::fabs(Dot(b.up, b.forward)) > tolerance ||
        std::fabs(Dot(b.right, b.forward)) > tolerance)
        return false;
    return Dot(Cross(b.right, b.up), b.forward) > 0;
}

// Above this aspect the game stops widening the view and keeps the height's
// FOV fixed: The Third's FOV conversion (the function the main view's setup
// asks for the vertical FOV) holds 2.4 as the widest it follows, and IV's
// (read at +0xA007A0 in sr_hv.exe, 2026-11-12) holds the same.
constexpr double kWidestAspect = 2.4;

// A pixel offset as the HUD's int getters answer it, held well inside an int.
inline int RoundOffset(double v) { return static_cast<int>(std::lround(std::fmax(-1e6, std::fmin(1e6, v)))); }

// The HUD's reticle moved onto the drawn view: the clean screen point the
// update works out from the offsets (`ox`, `oy`) and the lift, as a direction
// through the clean camera's `rows`, and where that direction shows through
// the `drawn` rows, with the offsets that put it there. Pixels on a `w` by `h`
// screen, y down; `fov` is the camera's horizontal FOV in degrees.
struct ReticlePlace {
    double cleanX = 0, cleanY = 0;
    double drawnX = 0, drawnY = 0;
    int offsetX = 0, offsetY = 0;
};

inline ReticlePlace PlaceReticle(const Basis& rows, const Basis& drawn, float fov, double w, double h, int lift, int ox, int oy) {
    ReticlePlace p;
    const double aspect = w / h;
    const double tanH = std::tan(fov / 2.0 / kDeg);
    const double tanV = tanH * (aspect > kWidestAspect ? 1.0 / kWidestAspect : 1.0 / aspect);
    const double f = (h / 2.0) / tanV;
    p.cleanX = w / 2.0 + ox;
    p.cleanY = h / 2.0 - lift - oy;
    const V3 d = rows.right * static_cast<float>((p.cleanX - w / 2.0) / f) + rows.up * static_cast<float>((h / 2.0 - p.cleanY) / f) + rows.forward;
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](V3 v) { return ::cameraunlock::unreal::FVector{v.x, v.y, v.z}; };
    const std::optional<rendering::NdcPoint> ndc = rendering::ProjectOffsetToNdc(
        vec(d), {vec(drawn.forward), vec(drawn.right), vec(drawn.up)}, (w / 2.0) / f, tanV, {1e-3, 0});
    if (ndc) {
        p.drawnX = w / 2.0 + ndc->x * (w / 2.0);
        p.drawnY = h / 2.0 - ndc->y * (h / 2.0);
    } else {
        // Behind the drawn view: off the screen, on the side it is turned from.
        p.drawnX = w / 2.0 + (Dot(d, drawn.right) >= 0 ? 8.0 : -8.0) * w;
        p.drawnY = h / 2.0;
    }
    p.offsetX = RoundOffset(p.drawnX - w / 2.0);
    p.offsetY = RoundOffset(h / 2.0 - lift - p.drawnY);
    return p;
}

}  // namespace uht::volition
