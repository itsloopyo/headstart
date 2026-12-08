// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "basis.h"

// The combine engine's two ways of handing over a view: a D3DX left-handed
// look-at matrix (MudRunner), and the eye, target and up its own look-at setter
// is given (SnowRunner). Both meet the shared pose code as a basis::Basis.
namespace uht::saber::combine::look_at {

// D3DXMatrixLookAtLH's output: the camera's right, up and forward are its first
// three columns. The eye is the call's own.
inline basis::Basis FromView(const float view[16], const float eye[3]) {
    basis::Basis b{};
    for (int k = 0; k < 3; ++k) {
        b.right[k] = view[4 * k], b.up[k] = view[4 * k + 1], b.forward[k] = view[4 * k + 2];
        b.eye[k] = eye[k];
    }
    return b;
}

// The look-at matrix of `b`, as D3DXMatrixLookAtLH lays it out.
inline void ToView(const basis::Basis& b, float view[16]) {
    const auto dot = [&](const float a[3]) { return a[0] * b.eye[0] + a[1] * b.eye[1] + a[2] * b.eye[2]; };
    for (int k = 0; k < 3; ++k) {
        view[4 * k] = b.right[k], view[4 * k + 1] = b.up[k], view[4 * k + 2] = b.forward[k], view[4 * k + 3] = 0;
    }
    view[12] = -dot(b.right), view[13] = -dot(b.up), view[14] = -dot(b.forward), view[15] = 1;
}

// The basis SnowRunner's look-at setter builds from (eye, at, up), and how far
// the target is from the eye. False when the target is on the eye, which gives
// no direction.
inline bool FromSetter(const float eye[3], const float at[3], const float up[3], basis::Basis& out, float& distance) {
    float f[3];
    for (int k = 0; k < 3; ++k) f[k] = at[k] - eye[k];
    distance = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(distance > 1e-6f)) return false;
    for (float& v : f) v /= distance;
    // The up the setter builds with: the one given, unless the view runs within
    // 0.8 degrees of it (|dot| >= 0.9999), where it takes world Z, or world Y when
    // the view also runs along Z (Steam 25529130's 0xDA3430 and its constants).
    const auto along = [&](const float v[3]) {
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return std::fabs(f[0] * v[0] + f[1] * v[1] + f[2] * v[2]) >= 0.9999f * l;
    };
    static constexpr float kZ[3] = {0, 0, 1}, kY[3] = {0, 1, 0};
    const float* u = !along(up) ? up : !along(kZ) ? kZ : kY;
    // The left-handed look-at basis the setter builds: right = up x forward, up = forward x right.
    const float r[3] = {u[1] * f[2] - u[2] * f[1], u[2] * f[0] - u[0] * f[2], u[0] * f[1] - u[1] * f[0]};
    const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    out = {};
    for (int k = 0; k < 3; ++k) {
        out.forward[k] = f[k];
        out.right[k] = r[k] / rl;
        out.eye[k] = eye[k];
    }
    out.up[0] = out.forward[1] * out.right[2] - out.forward[2] * out.right[1];
    out.up[1] = out.forward[2] * out.right[0] - out.forward[0] * out.right[2];
    out.up[2] = out.forward[0] * out.right[1] - out.forward[1] * out.right[0];
    return true;
}

}  // namespace uht::saber::combine::look_at
