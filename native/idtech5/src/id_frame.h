// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where id Tech's world meets the shared view frame (view_types.h:
// centimetres, X forward, Y right, Z up). id Tech is right-handed with X
// forward, Y LEFT and Z up, so the two differ by a mirror of Y and a scale. A
// view axis is an idMat3 whose rows are forward, left and up
// (wolfenstein-the-new-order-headtracking's notes "The camera";
// dishonored-2-headtracking's notes "The engine").
//
// Crossing through the shared frame gives the signs the Wolfenstein mod
// settled in game (src/tracker_feed.cpp: yaw negated, roll and x passed
// through) without restating them: a head turned right is a right turn in the
// shared frame, which the mirror makes a negative id Tech yaw.
namespace uht::idt {

inline constexpr double kDegPerRad = 57.295779513082320876798;
inline constexpr double kRadPerDeg = 0.017453292519943295769;

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

struct Mat3 {
    float m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const float* Row(int i) const { return m + i * 3; }
};

inline bool Finite(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Three finite, unit, mutually perpendicular rows, within what a float basis
// the engine built itself passes and a garbage read does not.
inline bool Orthonormal(const Mat3& a) {
    constexpr float kTolerance = 0.01f;
    const auto dot = [&](int i, int j) {
        return a.Row(i)[0] * a.Row(j)[0] + a.Row(i)[1] * a.Row(j)[1] + a.Row(i)[2] * a.Row(j)[2];
    };
    for (float v : a.m)
        if (!std::isfinite(v)) return false;
    for (int i = 0; i < 3; ++i)
        if (std::fabs(dot(i, i) - 1.0f) > kTolerance) return false;
    return std::fabs(dot(0, 1)) < kTolerance && std::fabs(dot(0, 2)) < kTolerance && std::fabs(dot(1, 2)) < kTolerance;
}

// The placement a view is constructed with: eye at the origin, axis identity.
inline bool Unplaced(const Vec3& org, const Mat3& axis) {
    if (org.x != 0 || org.y != 0 || org.z != 0) return false;
    for (int i = 0; i < 9; ++i)
        if (axis.m[i] != (i % 4 == 0 ? 1.0f : 0.0f)) return false;
    return true;
}

// The point that sits where `p` sits in the `from` view, relative to the `to`
// view instead: projected through `to`, it lands where `p` does through `from`.
inline Vec3 Rebase(const Vec3& p, const Vec3& fromOrigin, const Mat3& fromAxis, const Vec3& toOrigin, const Mat3& toAxis) {
    const float d[3] = {p.x - fromOrigin.x, p.y - fromOrigin.y, p.z - fromOrigin.z};
    Vec3 out = toOrigin;
    for (int i = 0; i < 3; ++i) {
        const float* f = fromAxis.Row(i);
        const float* t = toAxis.Row(i);
        const float along = f[0] * d[0] + f[1] * d[1] + f[2] * d[2];
        out.x += along * t[0];
        out.y += along * t[1];
        out.z += along * t[2];
    }
    return out;
}

// Whether two poses in the shared frame are exactly the same.
inline bool SamePose(const uht::Vec3& a, const uht::Rot& r, const uht::Vec3& b, const uht::Rot& s) {
    return a.x == b.x && a.y == b.y && a.z == b.z && r.pitch == s.pitch && r.yaw == s.yaw && r.roll == s.roll;
}

inline uht::Vec3 ToShared(const Vec3& v, double cmPerUnit) {
    return {v.x * cmPerUnit, -v.y * cmPerUnit, v.z * cmPerUnit};
}

inline Vec3 FromShared(const uht::Vec3& v, double cmPerUnit) {
    return {static_cast<float>(v.x / cmPerUnit), static_cast<float>(-v.y / cmPerUnit), static_cast<float>(v.z / cmPerUnit)};
}

namespace detail {
namespace cu = ::cameraunlock::unreal;
inline cu::FVector Mirror(double x, double y, double z) { return {x, -y, z}; }
inline double Dot(const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }
}  // namespace detail

// The rotation whose forward, right and up are the view's, read the way
// Unreal's FMatrix::Rotator reads a basis: yaw and pitch from forward, then
// roll as the angle from the unrolled right axis to the view's own.
inline uht::Rot AxisToRot(const Mat3& a) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FVector f = detail::Mirror(a.Row(0)[0], a.Row(0)[1], a.Row(0)[2]);
    const cu::FVector left = detail::Mirror(a.Row(1)[0], a.Row(1)[1], a.Row(1)[2]);
    const cu::FVector r{-left.X, -left.Y, -left.Z};
    const cu::FVector u = detail::Mirror(a.Row(2)[0], a.Row(2)[1], a.Row(2)[2]);
    uht::Rot out;
    out.yaw = std::atan2(f.Y, f.X) * kDegPerRad;
    out.pitch = std::atan2(f.Z, std::sqrt(f.X * f.X + f.Y * f.Y)) * kDegPerRad;
    const cu::FVector sy = cu::QuatRotateVec(cu::QuatFromEulerDeg(out.pitch, out.yaw, 0), {0, 1, 0});
    out.roll = std::atan2(detail::Dot(u, sy), detail::Dot(r, sy)) * kDegPerRad;
    return out;
}

inline Mat3 RotToAxis(const uht::Rot& rot) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rot.pitch, rot.yaw, rot.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector r = cu::QuatRotateVec(q, {0, 1, 0});
    const cu::FVector u = cu::QuatRotateVec(q, {0, 0, 1});
    const cu::FVector rows[3] = {detail::Mirror(f.X, f.Y, f.Z), detail::Mirror(-r.X, -r.Y, -r.Z), detail::Mirror(u.X, u.Y, u.Z)};
    Mat3 out;
    for (int i = 0; i < 3; ++i) {
        out.m[i * 3 + 0] = static_cast<float>(rows[i].X);
        out.m[i * 3 + 1] = static_cast<float>(rows[i].Y);
        out.m[i * 3 + 2] = static_cast<float>(rows[i].Z);
    }
    return out;
}

}  // namespace uht::idt
