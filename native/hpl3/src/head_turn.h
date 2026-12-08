// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>

#include <cameraunlock/camera/head_bones.h>

#include "frame.h"

// The arithmetic of turning a body's neck and head bones in HPL3's frame
// (head.cpp turns them in the game).
namespace uht::hpl3::head {

namespace head_bones = ::cameraunlock::camera::head_bones;

// The rotation with each column brought to unit length: a bone's world matrix
// may carry scale, which an angle read from the trace must not see.
inline Rot3 Unscaled(const Rot3& a, double* scale = nullptr) {
    Rot3 r = a;
    for (int col = 0; col < 3; ++col) {
        const double n = std::sqrt(a.m[col] * a.m[col] + a.m[3 + col] * a.m[3 + col] + a.m[6 + col] * a.m[6 + col]);
        if (scale && col == 0) *scale = n;
        for (int row = 0; row < 3; ++row) r.m[row * 3 + col] = n > 0 ? a.m[row * 3 + col] / n : 0;
    }
    return r;
}

// A general 3x3 inverse: a bone's world matrix may carry scale.
inline Rot3 Inverse(const Rot3& a) {
    const double* m = a.m;
    const double c00 = m[4] * m[8] - m[5] * m[7], c01 = m[5] * m[6] - m[3] * m[8], c02 = m[3] * m[7] - m[4] * m[6];
    const double det = m[0] * c00 + m[1] * c01 + m[2] * c02;
    Rot3 r{};
    r.m[0] = c00 / det;
    r.m[1] = (m[2] * m[7] - m[1] * m[8]) / det;
    r.m[2] = (m[1] * m[5] - m[2] * m[4]) / det;
    r.m[3] = c01 / det;
    r.m[4] = (m[0] * m[8] - m[2] * m[6]) / det;
    r.m[5] = (m[2] * m[3] - m[0] * m[5]) / det;
    r.m[6] = c02 / det;
    r.m[7] = (m[1] * m[6] - m[0] * m[7]) / det;
    r.m[8] = (m[0] * m[4] - m[1] * m[3]) / det;
    return r;
}

// The turn the head bone takes: the view's turn from `clean` to `drawn`, held
// to a neck's limits, in world space. Row-major, HPL3's axes.
inline Rot3 WorldTurn(const CameraPose& clean, const CameraPose& drawn) {
    const Rot3 c = Compose(clean.yaw, clean.pitch, clean.roll);
    const Rot3 view = Mul(Transpose(c), Compose(drawn.yaw, drawn.pitch, drawn.roll));
    double yaw, pitch, roll;
    Decompose(view, yaw, pitch, roll);
    // HPL3's yaw is positive to the left and its pitch up; the limits are a
    // neck's, the same in every engine.
    yaw = std::clamp(yaw, -head_bones::kYawLimit * kDeg, head_bones::kYawLimit * kDeg);
    pitch = std::clamp(pitch, -head_bones::kDownLimit * kDeg, head_bones::kUpLimit * kDeg);
    roll = std::clamp(roll, -head_bones::kRollLimit * kDeg, head_bones::kRollLimit * kDeg);
    return Mul(Mul(c, Compose(yaw, pitch, roll)), Transpose(c));
}

inline void TurnedLocal(const float local[16], const float world[16], const Rot3& turn, float out[16]) {
    // The world matrix W = P * L turned about its own origin is [T R | t], so
    // the local becomes L * W^-1 * [T R | t] = L * [R^-1 T R | 0], keeping its
    // translation.
    const Rot3 r = RotationOf(world);
    const Rot3 m = Mul(Mul(Inverse(r), turn), r);
    std::memcpy(out, local, 16 * sizeof(float));
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) {
            double v = 0;
            for (int k = 0; k < 3; ++k) v += local[row * 4 + k] * m.m[k * 3 + col];
            out[row * 4 + col] = static_cast<float>(v);
        }
}

}  // namespace uht::hpl3::head
