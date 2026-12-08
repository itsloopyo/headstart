// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where Saber's camera meets the neutral frame the shared pose code works in
// (centimetres, X forward, Y right, Z up; pitch up, yaw right).
//
// Every Saber game hands its camera over as world-space right, up and forward
// rows and an eye, in metres with Y up. They disagree on handedness: SnowRunner's
// right x up is forward, RoadCraft's is minus forward (roadcraft-headtracking).
// So the world's X is mirrored whenever the clean basis is
// left over right; the rows keep their roles, and the head turns toward the row
// the game calls right in both.
namespace uht::saber::basis {

namespace cu = ::cameraunlock::unreal;

struct Basis {
    float right[3], up[3], forward[3], eye[3];
};

struct Neutral {
    Vec3 location;
    Rot rotation;
    double mirror;  // +1 or -1: the sign the world's X takes into neutral Y
};

inline cu::FVector Map(const float v[3], double mirror, double scale) {
    return {v[2] * scale, mirror * v[0] * scale, v[1] * scale};
}

inline void Unmap(const cu::FVector& v, double mirror, double scale, float out[3]) {
    out[0] = static_cast<float>(mirror * v.Y / scale);
    out[1] = static_cast<float>(v.Z / scale);
    out[2] = static_cast<float>(v.X / scale);
}

inline double Dot(const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

inline cu::FVector Cross(const cu::FVector& a, const cu::FVector& b) {
    return {a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X};
}

inline constexpr double kDeg = 57.29577951308232;

inline Neutral ToNeutral(const Basis& b) {
    const double mirror = Dot(Cross(Map(b.forward, 1, 1), Map(b.right, 1, 1)), Map(b.up, 1, 1)) < 0 ? -1.0 : 1.0;
    const cu::FVector f = Map(b.forward, mirror, 1), r = Map(b.right, mirror, 1);
    const double pitch = std::asin(f.Z < -1 ? -1 : f.Z > 1 ? 1 : f.Z) * kDeg;
    const double yaw = std::atan2(f.Y, f.X) * kDeg;
    // The right axis the view would have with no roll, then how far `r` is turned from it about forward.
    const cu::FVector r0 = cu::QuatRotateVec(cu::QuatFromEulerDeg(pitch, yaw, 0), {0, 1, 0});
    const double roll = -std::atan2(Dot(Cross(r0, r), f), Dot(r0, r)) * kDeg;
    const cu::FVector eye = Map(b.eye, mirror, 100.0);
    return {{eye.X, eye.Y, eye.Z}, {pitch, yaw, roll}, mirror};
}

inline Basis FromNeutral(const Vec3& location, const Rot& rotation, double mirror) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    Basis b{};
    Unmap(cu::QuatRotateVec(q, {1, 0, 0}), mirror, 1, b.forward);
    Unmap(cu::QuatRotateVec(q, {0, 1, 0}), mirror, 1, b.right);
    Unmap(cu::QuatRotateVec(q, {0, 0, 1}), mirror, 1, b.up);
    Unmap({location.x, location.y, location.z}, mirror, 100.0, b.eye);
    return b;
}

}  // namespace uht::saber::basis
