// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>

#include <cameraunlock/math/angle_utils.h>
#include <cameraunlock/unreal/ue_math.h>

#include "profile.h"
#include "view_types.h"

// A game's camera, as the place it is at and the vectors it looks along and
// up by, to and from the shared view frame (view_types.h: centimetres, X
// forward, Y right, Z up). The profile's [view] axes say which game axis lies
// along each shared one, signed, and so carry the game's handedness: a
// right-handed game's map is a reflection.
namespace uht::exported::frame {

namespace cu = ::cameraunlock::unreal;

// tan(fov * kHalfDegToRad) is the tangent of half a FOV given in degrees.
constexpr double kHalfDegToRad = ::cameraunlock::math::kPi / 360.0;

struct Map {
    std::array<profile::Axis, 3> axes{};
    double unitsPerMetre = 1;
};

// A camera in the game's frame and units.
struct Basis {
    double position[3]{};
    double forward[3]{};  // the way it looks
    double up[3]{};
};

inline cu::FVector ToShared(const Map& m, const double v[3]) {
    return {m.axes[0].sign * v[m.axes[0].component], m.axes[1].sign * v[m.axes[1].component],
            m.axes[2].sign * v[m.axes[2].component]};
}

inline void FromShared(const Map& m, const cu::FVector& s, double out[3]) {
    const double in[3] = {s.X, s.Y, s.Z};
    for (int i = 0; i < 3; ++i) out[m.axes[i].component] = m.axes[i].sign * in[i];
}

// A point in the game's units, as the shared frame's centimetres, and back.
inline cu::FVector ToSharedCm(const Map& m, const double v[3]) {
    const cu::FVector p = ToShared(m, v);
    const double cm = 100.0 / m.unitsPerMetre;
    return {p.X * cm, p.Y * cm, p.Z * cm};
}

inline void FromSharedCm(const Map& m, const cu::FVector& cm, double out[3]) {
    const double units = m.unitsPerMetre / 100.0;
    FromShared(m, {cm.X * units, cm.Y * units, cm.Z * units}, out);
}

// The way a view along `r` looks, in the shared frame.
inline cu::FVector LookOf(const Rot& r) { return cu::QuatRotateVec(cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll), {1, 0, 0}); }

inline cu::FVector Cross(const cu::FVector& a, const cu::FVector& b) {
    return {a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X};
}

inline double Dot(const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

inline cu::FVector Unit(const cu::FVector& v) {
    const double n = std::sqrt(Dot(v, v));
    return n > 0 ? cu::FVector{v.X / n, v.Y / n, v.Z / n} : v;
}

// The shared right axis of a basis: in the shared (left-handed) frame, up
// crossed with forward.
inline cu::FVector SharedRight(const Map& m, const Basis& b) {
    return Unit(Cross(ToShared(m, b.up), ToShared(m, b.forward)));
}

inline void ToView(const Map& m, const Basis& b, Vec3& location, Rot& rotation) {
    const cu::FVector p = ToSharedCm(m, b.position);
    location = {p.X, p.Y, p.Z};
    const cu::FVector fwd = Unit(ToShared(m, b.forward));
    const cu::FVector right = Unit(Cross(ToShared(m, b.up), fwd));
    const cu::FVector up = Cross(fwd, right);
    // The rotation whose columns are forward, right and up, as a quaternion.
    const double r00 = fwd.X, r01 = right.X, r02 = up.X;
    const double r10 = fwd.Y, r11 = right.Y, r12 = up.Y;
    const double r20 = fwd.Z, r21 = right.Z, r22 = up.Z;
    cu::FQuat4d q{};
    const double trace = r00 + r11 + r22;
    if (trace > 0) {
        const double s = std::sqrt(trace + 1.0) * 2.0;
        q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25 * s};
    } else if (r00 > r11 && r00 > r22) {
        const double s = std::sqrt(1.0 + r00 - r11 - r22) * 2.0;
        q = {0.25 * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
    } else if (r11 > r22) {
        const double s = std::sqrt(1.0 + r11 - r00 - r22) * 2.0;
        q = {(r01 + r10) / s, 0.25 * s, (r12 + r21) / s, (r02 - r20) / s};
    } else {
        const double s = std::sqrt(1.0 + r22 - r00 - r11) * 2.0;
        q = {(r02 + r20) / s, (r12 + r21) / s, 0.25 * s, (r10 - r01) / s};
    }
    const double n = std::sqrt(q.X * q.X + q.Y * q.Y + q.Z * q.Z + q.W * q.W);
    const cu::FRotator r = cu::QuatToRotator({q.X / n, q.Y / n, q.Z / n, q.W / n});
    rotation = {r.Pitch, r.Yaw, r.Roll};
}

// The basis for a view, and the game's right vector for it.
inline void FromView(const Map& m, const Vec3& location, const Rot& rotation, Basis& out, double right[3]) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    FromSharedCm(m, {location.x, location.y, location.z}, out.position);
    FromShared(m, cu::QuatRotateVec(q, {1, 0, 0}), out.forward);
    FromShared(m, cu::QuatRotateVec(q, {0, 0, 1}), out.up);
    FromShared(m, cu::QuatRotateVec(q, {0, 1, 0}), right);
}

}  // namespace uht::exported::frame
