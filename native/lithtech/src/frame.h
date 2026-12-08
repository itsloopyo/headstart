// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/math/angle_utils.h>
#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "lt.h"
#include "view_types.h"

// Where LithTech's frame meets the shared one (view_types.h). LithTech has x
// right, y up and z forward in centimetres (1 unit is 1 cm: fear-headtracking
// src/engine_boundary.h, measured in game); the shared frame has X forward, Y
// right and Z up, also in centimetres. Both are left-handed and the one maps to
// the other by a cyclic swap of the axes, a proper rotation, so a quaternion's
// vector part swaps the same way and its sense of turn is kept.
namespace uht::lithtech {

namespace cu = ::cameraunlock::unreal;
using ::cameraunlock::math::kPi;

inline Vec3 ToShared(const lt::Vector& v) { return {v.z, v.x, v.y}; }
inline lt::Vector FromShared(const Vec3& v) {
    return {static_cast<float>(v.y), static_cast<float>(v.z), static_cast<float>(v.x)};
}

inline cu::FQuat4d ToSharedQuat(const lt::Rotation& q) { return {q.z, q.x, q.y, q.w}; }
inline lt::Rotation FromSharedQuat(const cu::FQuat4d& q) {
    return {static_cast<float>(q.Y), static_cast<float>(q.Z), static_cast<float>(q.X), static_cast<float>(q.W)};
}

inline Rot ToShared(const lt::Rotation& q) {
    const cu::FRotator r = cu::QuatToRotator(ToSharedQuat(q));
    return {r.Pitch, r.Yaw, r.Roll};
}
inline lt::Rotation FromShared(const Rot& r) { return FromSharedQuat(cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll)); }

// The engine's quaternion product, a then b applied as b first.
inline lt::Rotation Mul(const lt::Rotation& a, const lt::Rotation& b) {
    return FromSharedQuat(cu::QuatMul(ToSharedQuat(a), ToSharedQuat(b)));
}
inline lt::Rotation Inverse(const lt::Rotation& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline lt::Rotation Normalized(const lt::Rotation& q) {
    const double n = std::sqrt(static_cast<double>(q.x) * q.x + static_cast<double>(q.y) * q.y +
                               static_cast<double>(q.z) * q.z + static_cast<double>(q.w) * q.w);
    return {static_cast<float>(q.x / n), static_cast<float>(q.y / n), static_cast<float>(q.z / n), static_cast<float>(q.w / n)};
}

inline lt::Vector Rotate(const lt::Rotation& q, const lt::Vector& v) {
    const cu::FVector r = cu::QuatRotateVec(ToSharedQuat(q), {v.z, v.x, v.y});
    return {static_cast<float>(r.Y), static_cast<float>(r.Z), static_cast<float>(r.X)};
}

inline lt::Vector Forward(const lt::Rotation& q) { return Rotate(q, {0, 0, 1}); }

inline double Dot(const lt::Vector& a, const lt::Vector& b) {
    return static_cast<double>(a.x) * b.x + static_cast<double>(a.y) * b.y + static_cast<double>(a.z) * b.z;
}
inline double Distance(const lt::Vector& a, const lt::Vector& b) {
    const double x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

struct ScreenPoint {
    double x = 0, y = 0;  // 0 to 1 across the frame, x rightward and y downward
};

// Where `world` falls in a frame drawn from `eye` with these full fields of
// view (radians), as a pinhole camera sees it; false behind the eye.
inline bool Project(const lt::RigidTransform& eye, const lt::Vector& world, double fovX, double fovY, ScreenPoint& out) {
    namespace rendering = ::cameraunlock::rendering;
    if (!(fovX > 0) || !(fovY > 0)) return false;
    const cu::FQuat4d q = ToSharedQuat(eye.rot);
    const rendering::ViewBasis basis{cu::QuatRotateVec(q, {1, 0, 0}), cu::QuatRotateVec(q, {0, 1, 0}), cu::QuatRotateVec(q, {0, 0, 1})};
    const Vec3 offset = ToShared(lt::Vector{world.x - eye.pos.x, world.y - eye.pos.y, world.z - eye.pos.z});
    const std::optional<rendering::NdcPoint> ndc = rendering::ProjectOffsetToNdc(
        {offset.x, offset.y, offset.z}, basis, std::tan(fovX / 2), std::tan(fovY / 2), {0, 0});
    if (!ndc) return false;
    out.x = 0.5 + 0.5 * ndc->x;
    out.y = 0.5 - 0.5 * ndc->y;
    return true;
}

// Whether a view drawn at `fovDeg` is zoomed against the un-zoomed `baseDeg`
// (both on one axis): narrower than kZoomedBelow of it in half-angle tangents,
// which is how far the picture is magnified. Nothing while either is unknown.
constexpr double kZoomedBelow = 0.95;
inline std::optional<bool> Zoomed(double fovDeg, double baseDeg) {
    if (!(fovDeg > 0) || !(baseDeg > 0) || !(fovDeg < 180) || !(baseDeg < 180)) return std::nullopt;
    constexpr double kHalfDegToRad = kPi / 360.0;
    return std::tan(fovDeg * kHalfDegToRad) / std::tan(baseDeg * kHalfDegToRad) < kZoomedBelow;
}

// The degrees between two rotations' forward axes.
inline double AngleBetween(const lt::Vector& a, const lt::Vector& b) {
    const double c = Dot(a, b) / std::sqrt(Dot(a, a) * Dot(b, b));
    return std::acos(c > 1 ? 1 : c < -1 ? -1 : c) * 180.0 / kPi;
}

}  // namespace uht::lithtech
