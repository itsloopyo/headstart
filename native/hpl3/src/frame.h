// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "view_types.h"

// HPL3's camera, and the one place it meets the shared frame (view_types.h).
//
// HPL3 works in metres with X right, Y up and Z backwards; a camera at zero
// angles looks down -Z. cCamera keeps pitch, yaw and roll in radians and builds
// its view from R = Ry(yaw) * Rx(pitch) * Rz(roll), so positive yaw turns left,
// positive pitch looks up and positive roll lifts the right side
// (amnesia-rebirth-headtracking src/hpl_math.h, read off cCamera::UpdateView).
// In the shared frame yaw is positive to the right and roll positive with the
// right side down, so both change sign at this boundary and pitch does not.
// Through PoseApplier that puts the tracker's yaw on the camera negated and its
// pitch and roll as they are, the signs the fleet's HPL mods settled in game
// (amnesia-the-dark-descent-headtracking, soma-headtracking src/hpl_math.h).
namespace uht::hpl3 {

struct CameraPose {
    double pitch = 0, yaw = 0, roll = 0;  // radians
    double pos[3] = {0, 0, 0};             // metres
};

inline constexpr double kDeg = kPi / 180.0;
// The game clamps its own pitch short of vertical; past it the view flips.
inline constexpr double kMaxPitchDeg = 89.5;
inline Vec3 ToShared(const double pos[3]) {
    return {-pos[2] * kCmPerMetre, pos[0] * kCmPerMetre, pos[1] * kCmPerMetre};
}
inline void FromShared(const Vec3& v, double pos[3]) {
    pos[0] = v.y / kCmPerMetre;
    pos[1] = v.z / kCmPerMetre;
    pos[2] = -v.x / kCmPerMetre;
}

inline Rot ToShared(const CameraPose& p) { return {p.pitch / kDeg, -p.yaw / kDeg, -p.roll / kDeg}; }
inline void FromShared(const Rot& r, CameraPose& p) {
    double pitch = r.pitch;
    if (pitch > kMaxPitchDeg) pitch = kMaxPitchDeg;
    if (pitch < -kMaxPitchDeg) pitch = -kMaxPitchDeg;
    p.pitch = pitch * kDeg;
    p.yaw = -r.yaw * kDeg;
    p.roll = -r.roll * kDeg;
}

// The camera drawn for the view the pose code gave back for `clean`, which
// ToShared read as `cleanLocation` and `cleanRotation`; nothing when the view
// came back unchanged. Told in the shared frame: the way to degrees and back
// is not exact, and FromShared clamps the pitch, so a camera nothing moved
// would otherwise not compare equal to the game's own.
inline std::optional<CameraPose> Posed(const CameraPose& clean, const Vec3& cleanLocation, const Rot& cleanRotation,
                                       const Vec3& location, const Rot& rotation) {
    if (location.x == cleanLocation.x && location.y == cleanLocation.y && location.z == cleanLocation.z &&
        rotation.pitch == cleanRotation.pitch && rotation.yaw == cleanRotation.yaw && rotation.roll == cleanRotation.roll)
        return std::nullopt;
    CameraPose drawn = clean;
    FromShared(location, drawn.pos);
    FromShared(rotation, drawn);
    return drawn;
}

// A rotation, row-major m[row * 3 + col]; its columns are the camera's right,
// up and backward axes in world space.
struct Rot3 {
    double m[9];
};

inline Rot3 Compose(double yaw, double pitch, double roll) {
    const double cy = std::cos(yaw), sy = std::sin(yaw);
    const double cp = std::cos(pitch), sp = std::sin(pitch);
    const double cr = std::cos(roll), sr = std::sin(roll);
    return {{cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp,  //
             cp * sr, cp * cr, -sp,                                    //
             -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp}};
}

// The angles Compose takes to build `r`. Straight up or down, yaw and roll turn
// about the same axis and the whole turn is given to yaw.
inline void Decompose(const Rot3& r, double& yaw, double& pitch, double& roll) {
    double sp = -r.m[5];
    if (sp > 1) sp = 1;
    if (sp < -1) sp = -1;
    pitch = std::asin(sp);
    if (std::sqrt(1 - sp * sp) > 1e-6) {
        roll = std::atan2(r.m[3], r.m[4]);
        yaw = std::atan2(r.m[2], r.m[8]);
    } else {
        roll = 0;
        yaw = sp > 0 ? std::atan2(r.m[1], r.m[0]) : std::atan2(-r.m[1], r.m[0]);
    }
}

// cCamera's rotation matrix, the one its matrix rotate mode draws through,
// holds the orientation transposed in a row-major 4x4.
inline Rot3 FromCameraMatrix(const float m[16]) {
    Rot3 r{};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) r.m[row * 3 + col] = m[col * 4 + row];
    return r;
}

inline void ToCameraMatrix(const Rot3& r, float m[16]) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            m[row * 4 + col] = row < 3 && col < 3 ? static_cast<float>(r.m[col * 3 + row]) : (row == col ? 1.0f : 0.0f);
}

// Where a camera at these angles looks, in world space.
inline void Forward(double yaw, double pitch, double out[3]) {
    out[0] = -std::sin(yaw) * std::cos(pitch);
    out[1] = std::sin(pitch);
    out[2] = -std::cos(yaw) * std::cos(pitch);
}

inline Rot3 Mul(const Rot3& a, const Rot3& b) {
    Rot3 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) r.m[i * 3 + j] += a.m[i * 3 + k] * b.m[k * 3 + j];
    return r;
}

inline Rot3 Transpose(const Rot3& a) {
    Rot3 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i * 3 + j] = a.m[j * 3 + i];
    return r;
}

// A cMatrixf's rotation part (row-major, translation in the last column).
inline Rot3 RotationOf(const float m[16]) {
    Rot3 r{};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) r.m[row * 3 + col] = m[row * 4 + col];
    return r;
}

// Puts `r` in as a cMatrixf's rotation part, leaving the rest of it.
inline void SetRotation(float m[16], const Rot3& r) {
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) m[row * 4 + col] = static_cast<float>(r.m[row * 3 + col]);
}

// The square of the distance from a cMatrixf's translation to `p`.
inline double SquaredDistance(const float m[16], const double p[3]) {
    const double dx = m[3] - p[0], dy = m[7] - p[1], dz = m[11] - p[2];
    return dx * dx + dy * dy + dz * dz;
}

// The same turn as `r` about the same axis, through `scale` times the angle.
inline Rot3 ScaleTurn(const Rot3& r, double scale) {
    const double c = (r.m[0] + r.m[4] + r.m[8] - 1) / 2;
    const double angle = std::acos(c > 1 ? 1 : c < -1 ? -1 : c);
    const double s = std::sin(angle);
    if (!(std::fabs(s) > 1e-9)) return angle < 1 ? Rot3{{1, 0, 0, 0, 1, 0, 0, 0, 1}} : r;
    const double axis[3] = {(r.m[7] - r.m[5]) / (2 * s), (r.m[2] - r.m[6]) / (2 * s), (r.m[3] - r.m[1]) / (2 * s)};
    const double a = angle * scale, ca = std::cos(a), sa = std::sin(a), t = 1 - ca;
    const double x = axis[0], y = axis[1], z = axis[2];
    return {{t * x * x + ca, t * x * y - sa * z, t * x * z + sa * y,  //
             t * x * y + sa * z, t * y * y + ca, t * y * z - sa * x,  //
             t * x * z - sa * y, t * y * z + sa * x, t * z * z + ca}};
}

// A camera's orientation as a quaternion, and a quaternion as a Rot3: the
// matrix's columns are where the turn takes +X, +Y and +Z.
inline ::cameraunlock::unreal::FQuat4d Orientation(const CameraPose& p) {
    const Rot3 r = Compose(p.yaw, p.pitch, p.roll);
    return ::cameraunlock::unreal::QuatFromAxes({r.m[0], r.m[3], r.m[6]}, {r.m[1], r.m[4], r.m[7]}, {r.m[2], r.m[5], r.m[8]});
}

inline Rot3 FromQuat(const ::cameraunlock::unreal::FQuat4d& q) {
    Rot3 r{};
    for (int col = 0; col < 3; ++col) {
        const ::cameraunlock::unreal::FVector c =
            ::cameraunlock::unreal::QuatRotateVec(q, {col == 0 ? 1.0 : 0.0, col == 1 ? 1.0 : 0.0, col == 2 ? 1.0 : 0.0});
        r.m[col] = c.X;
        r.m[3 + col] = c.Y;
        r.m[6 + col] = c.Z;
    }
    return r;
}

// The world turn that carries the clean view to one turned `multiplier` times
// as far as the head turned it to the drawn view.
inline Rot3 FollowTurn(const CameraPose& clean, const CameraPose& drawn, double multiplier) {
    return FromQuat(::cameraunlock::effects::FollowTurn(Orientation(clean), Orientation(drawn), multiplier));
}

// Where `target` (world, metres) falls in the picture drawn from `eye` with a
// vertical field of `fov` radians at `aspect`: x right and y up, -1 to 1 across
// the frame. False when it lies at or behind the plane of the eye, where no
// screen position marks it.
inline bool Project(const CameraPose& eye, const double target[3], double fov, double aspect, double& x, double& y) {
    namespace rendering = ::cameraunlock::rendering;
    const Rot3 r = Compose(eye.yaw, eye.pitch, eye.roll);
    const rendering::ViewBasis basis{{-r.m[2], -r.m[5], -r.m[8]}, {r.m[0], r.m[3], r.m[6]}, {r.m[1], r.m[4], r.m[7]}};
    const double tanY = std::tan(fov / 2);
    const std::optional<rendering::NdcPoint> ndc = rendering::ProjectPointToNdc(
        {target[0], target[1], target[2]}, {eye.pos[0], eye.pos[1], eye.pos[2]}, basis, tanY * aspect, tanY, {1e-3, 0});
    if (!ndc) return false;
    x = ndc->x;
    y = ndc->y;
    return true;
}

}  // namespace uht::hpl3
