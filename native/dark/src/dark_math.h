// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of the Dark Engine's camera, with no game in it.
//
// The world is right-handed with z up, and an object faces its own +x. An
// orientation is three 16-bit angles, a full turn to 65536: bank (about x),
// pitch (about y) and heading (about z), turned heading first, so its matrix
// is Rz(heading) * Ry(pitch) * Rx(bank) and its columns are the forward, left
// and up axes. That is the order the engine's angles-to-matrix routine calls
// its three single-axis turns in, and the engine's matrix-to-angles routine
// reads them back the same way: heading atan2(forward.y, forward.x), pitch
// asin(-forward.z), bank atan2(left.z, up.z) (both read on Thief Gold's
// THIEF.EXE). So a positive pitch looks down and a positive heading turns
// left. The shared frame (view_types.h) has x forward, y right, z up, so a
// world vector goes into it as (x, -y, z).
namespace uht::dark {

namespace cu = ::cameraunlock::unreal;

// The Dark Engine measures in feet: NewDark's own material documentation
// (System Shock 2's doc/material-format.txt) gives world units as feet.
constexpr double kCmPerUnit = 30.48;

constexpr double kAngleUnitsPerTurn = 65536.0;

using namespace ::uht::vec;

// The engine's angles: bank, pitch, heading.
struct Angles {
    std::uint16_t bank = 0, pitch = 0, heading = 0;
};

// An orientation's axes in the world.
struct Axes {
    V3 forward, left, up;
};

inline double Radians(std::uint16_t a) { return a * (2.0 * kPi / kAngleUnitsPerTurn); }

inline std::uint16_t FromRadians(double r) {
    const double units = std::fmod(r * (kAngleUnitsPerTurn / (2.0 * kPi)), kAngleUnitsPerTurn);
    const long rounded = std::lround(units < 0 ? units + kAngleUnitsPerTurn : units);
    return static_cast<std::uint16_t>(rounded & 0xFFFF);
}

// Rz(heading) * Ry(pitch) * Rx(bank), by columns.
inline Axes AxesOf(const Angles& a) {
    const double cb = std::cos(Radians(a.bank)), sb = std::sin(Radians(a.bank));
    const double cp = std::cos(Radians(a.pitch)), sp = std::sin(Radians(a.pitch));
    const double ch = std::cos(Radians(a.heading)), sh = std::sin(Radians(a.heading));
    Axes out;
    out.forward = {ch * cp, sh * cp, -sp};
    out.left = {ch * sp * sb - sh * cb, sh * sp * sb + ch * cb, cp * sb};
    out.up = {ch * sp * cb + sh * sb, sh * sp * cb - ch * sb, cp * cb};
    return out;
}

// The angles of these axes, as the engine's matrix-to-angles routine reads them.
inline Angles AnglesOf(const Axes& a) {
    const double fz = std::fmax(-1.0, std::fmin(1.0, a.forward.z));
    Angles out;
    out.pitch = FromRadians(std::asin(-fz));
    out.heading = FromRadians(std::atan2(a.forward.y, a.forward.x));
    out.bank = FromRadians(std::atan2(a.left.z, a.up.z));
    return out;
}

inline cu::FVector ToSharedDir(const V3& v) { return {v.x, -v.y, v.z}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {v.X, -v.Y, v.Z}; }

// The camera in the shared frame: centimetres, and the turn as pitch, yaw, roll.
inline void ToShared(const V3& eye, const Angles& angles, Vec3& location, Rot& rotation) {
    const Axes a = AxesOf(angles);
    const cu::FVector right = ToSharedDir(a.left * -1.0);
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(a.forward), right, ToSharedDir(a.up)));
    rotation = {r.Pitch, r.Yaw, r.Roll};
    const cu::FVector e = ToSharedDir(eye);
    location = {e.X * kCmPerUnit, e.Y * kCmPerUnit, e.Z * kCmPerUnit};
}

inline Axes AxesFromShared(const Rot& rotation) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    Axes out;
    out.forward = FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}));
    out.left = FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0})) * -1.0;
    out.up = FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1}));
    return out;
}

inline Angles AnglesFromShared(const Rot& rotation) { return AnglesOf(AxesFromShared(rotation)); }

// A shared-frame point in centimetres as a world point in feet.
inline V3 FromSharedPoint(const Vec3& cm) { return FromSharedDir({cm.x, cm.y, cm.z}) * (1.0 / kCmPerUnit); }

// The horizontal FOV the engine draws at, in degrees, for the reference 4:3
// screen: its 3D library takes a zoom, the camera's own times the game's FOV
// scale, and a zoom of 1 is 90 degrees wide. NewDark sets that scale to
// 1 / tan(fov / 2) from its "fov" setting, whose documentation (System Shock 2's
// doc/new_config_vars.txt) gives that FOV for a 4:3 screen.
inline double FovX43Deg(double zoom) { return 2.0 * std::atan(1.0 / zoom) * 180.0 / kPi; }

// Where a world point shows on a screen drawn from `eye` at `angles`, in
// pixels, for a screen whose centre is (cx, cy); `atInfinity` takes `point` as
// a direction instead. False when it is behind the view or on its plane. The
// 4:3 FOV `zoom` gives is kept by the screen's height (NewDark's Hor+), or by
// its width when `lockHfov` (NewDark's widescreen_lock_hfov); at 4:3 the two
// agree.
inline bool OnScreen(const V3& point, bool atInfinity, const V3& eye, const Angles& angles, double zoom, bool lockHfov, double cx,
                     double cy, double& x, double& y) {
    const Axes d = AxesOf(angles);
    const V3 v = atInfinity ? point : point - eye;
    const double forward = Dot(v, d.forward);
    if (!(forward > 0.01 * Length(v))) return false;
    const double focal = (lockHfov ? cx : cy * 4.0 / 3.0) * zoom;
    x = cx - Dot(v, d.left) / forward * focal;
    y = cy - Dot(v, d.up) / forward * focal;
    return true;
}

}  // namespace uht::dark
