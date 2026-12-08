// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

// The arithmetic of turning a head-mounted light by the head, in CryEngine's
// own terms: a Quat is x, y, z, w in memory, a camera matrix is row-major 3x4
// with columns right, forward, up and position (prey-headtracking
// src/PreyHeadTracking/utility/Flashlight.cpp, CameraMath.cpp).
namespace uht::cry::light {

struct Q {
    float x = 0, y = 0, z = 0, w = 1;
};

inline Q Mul(const Q& a, const Q& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

inline Q Normalized(const Q& q) {
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

// `v` turned by `q`.
inline void Rotate(const Q& q, const float v[3], float out[3]) {
    const Q p{v[0], v[1], v[2], 0};
    const Q r = Mul(Mul(q, p), Q{-q.x, -q.y, -q.z, q.w});
    out[0] = r.x;
    out[1] = r.y;
    out[2] = r.z;
}

// The rotation whose columns are the matrix's first three.
inline Q FromBasis(const float m[12]) {
    const float r00 = m[0], r01 = m[1], r02 = m[2];
    const float r10 = m[4], r11 = m[5], r12 = m[6];
    const float r20 = m[8], r21 = m[9], r22 = m[10];
    const float trace = r00 + r11 + r22;
    Q q;
    if (trace > 0) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s};
    } else if (r00 > r11 && r00 > r22) {
        const float s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
        q = {0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
    } else if (r11 > r22) {
        const float s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
        q = {(r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s};
    } else {
        const float s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
        q = {(r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s};
    }
    return Normalized(q);
}

// The world turn that takes the clean camera to the tracked one, its angle
// scaled by `multiplier` about the same axis. A lamp turned by this leads the
// eyes the way the fleet's LightMultiplier does.
inline Q HeadTurn(const float clean[12], const float tracked[12], float multiplier) {
    const Q c = FromBasis(clean), t = FromBasis(tracked);
    Q d = Normalized(Mul(t, Q{-c.x, -c.y, -c.z, c.w}));
    if (d.w < 0) d = {-d.x, -d.y, -d.z, -d.w};
    const float s = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (s < 1e-6f) return {};
    const float half = std::atan2(s, d.w) * multiplier;
    const float k = std::sin(half) / s;
    return {d.x * k, d.y * k, d.z * k, std::cos(half)};
}

// Whether a light at `pos` facing `rot`'s forward (+Y) rides the head: within
// 1.5 m of the clean eye and pointing within about 25 degrees of where it looks.
// Other lights ride the player too, one with a near-identity rotation, so being
// on the eye is not enough (Flashlight.cpp kOnEyeDistSquared, kFacingViewDot).
inline bool RidesTheHead(const float pos[3], const Q& rot, const float clean[12]) {
    const float d[3] = {pos[0] - clean[3], pos[1] - clean[7], pos[2] - clean[11]};
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 2.25f) return false;
    const float y[3] = {0, 1, 0};
    float f[3];
    Rotate(rot, y, f);
    return f[0] * clean[1] + f[1] * clean[5] + f[2] * clean[9] >= 0.9f;
}

}  // namespace uht::cry::light
