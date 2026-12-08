// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <string>

#include "ue3_reticle.h"
#include "view_types.h"

// The arithmetic of [hud_projection] on UE3: the world-to-clip matrix a camera
// keeps for its native HUD code, which places world-pinned markers and prompts
// through it (Thief's ThiefCamera keeps it as
// mInvRotationInvTranslationPerspectiveMatrix, built each Update from the clean
// view and mPerspetiveMatrix; thief-headtracking's notes, "World-anchored
// HUD"). Rewritten with the head's turn and move after the camera builds it,
// the markers sit on their places in the drawn view. Engine calls are in
// ue3_view_hook.cpp.
namespace uht::ue3hud {

// A UE3 matrix, row-vector form, [row * 4 + column].
using Matrix = std::array<double, 16>;

inline Matrix Multiply(const Matrix& a, const Matrix& b) {
    Matrix out{};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            double sum = 0;
            for (int k = 0; k < 4; ++k) sum += a[row * 4 + k] * b[k * 4 + col];
            out[row * 4 + col] = sum;
        }
    return out;
}

// Gauss-Jordan with partial pivoting; none for a singular matrix.
inline std::optional<Matrix> Inverse(const Matrix& m) {
    Matrix a = m, inv{};
    for (int i = 0; i < 4; ++i) inv[i * 5] = 1;
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        for (int row = col + 1; row < 4; ++row)
            if (std::fabs(a[row * 4 + col]) > std::fabs(a[pivot * 4 + col])) pivot = row;
        if (!(std::fabs(a[pivot * 4 + col]) > 1e-12)) return std::nullopt;
        for (int k = 0; k < 4; ++k) {
            std::swap(a[col * 4 + k], a[pivot * 4 + k]);
            std::swap(inv[col * 4 + k], inv[pivot * 4 + k]);
        }
        const double d = a[col * 4 + col];
        for (int k = 0; k < 4; ++k) {
            a[col * 4 + k] /= d;
            inv[col * 4 + k] /= d;
        }
        for (int row = 0; row < 4; ++row) {
            if (row == col) continue;
            const double f = a[row * 4 + col];
            for (int k = 0; k < 4; ++k) {
                a[row * 4 + k] -= f * a[col * 4 + k];
                inv[row * 4 + k] -= f * inv[col * 4 + k];
            }
        }
    }
    return inv;
}

// The view matrix of an eye with axes right, up and forward (UE3's view space
// has x right, y up and z forward): the axes as columns, -dot(eye, axis) below.
inline Matrix View(const Vec3& eye, const Vec3 (&axes)[3]) {
    Matrix v{};
    for (int col = 0; col < 3; ++col) {
        v[0 * 4 + col] = axes[col].x;
        v[1 * 4 + col] = axes[col].y;
        v[2 * 4 + col] = axes[col].z;
        v[3 * 4 + col] = -ue3reticle::Dot(eye, axes[col]);
    }
    v[15] = 1;
    return v;
}

// The head's pose against the clean view, in the clean view's own axes (right,
// up, forward): turn[i][j] is how far drawn axis i lies along clean axis j, and
// move[j] how far the drawn eye is from the clean one along clean axis j.
struct HeadDelta {
    double turn[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    double move[3] = {0, 0, 0};
    Vec3 cleanForward{1, 0, 0};
};

inline HeadDelta DeltaOf(const Vec3& cleanEye, const Rot& clean, const Vec3& eye, const Rot& view) {
    const ue3reticle::Basis c = ue3reticle::RotatorBasis(clean), v = ue3reticle::RotatorBasis(view);
    const Vec3 ca[3] = {c.right, c.up, c.forward}, va[3] = {v.right, v.up, v.forward};
    const Vec3 moved{eye.x - cleanEye.x, eye.y - cleanEye.y, eye.z - cleanEye.z};
    HeadDelta d;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) d.turn[i][j] = ue3reticle::Dot(va[i], ca[j]);
        d.move[i] = ue3reticle::Dot(moved, ca[i]);
    }
    d.cleanForward = c.forward;
    return d;
}

// The camera's matrix `vp`, built from its view and `projection`, rebuilt with
// the head's delta applied to that view; none with `why` when `vp` is not a
// rigid view times `projection`, or faces more than 45 degrees from the clean
// view the delta was taken against (another camera, a cutscene's). The delta
// is a frame old, so a quick turn of the mouse moves the camera some degrees
// from it (a Thief run tripped a 10 degree bound turning).
inline std::optional<Matrix> DrawnViewProjection(const float* vp, const float* projection, const HeadDelta& d,
                                                 std::string& why) {
    Matrix game{}, p{};
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(vp[i]) || !std::isfinite(projection[i])) {
            why = "a matrix holds a value that is not a number";
            return std::nullopt;
        }
        game[i] = vp[i];
        p[i] = projection[i];
    }
    const auto unproject = Inverse(p);
    if (!unproject) {
        why = "the projection has no inverse";
        return std::nullopt;
    }
    const Matrix v = Multiply(game, *unproject);
    Vec3 axes[3];
    for (int col = 0; col < 3; ++col) axes[col] = {v[col], v[4 + col], v[8 + col]};
    constexpr double kRigid = 2e-3;
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(ue3reticle::Dot(axes[i], axes[i]) - 1) > kRigid || std::fabs(v[i * 4 + 3]) > kRigid) {
            why = "the matrix is not a rigid view times the projection";
            return std::nullopt;
        }
        for (int j = i + 1; j < 3; ++j)
            if (std::fabs(ue3reticle::Dot(axes[i], axes[j])) > kRigid) {
                why = "the matrix is not a rigid view times the projection";
                return std::nullopt;
            }
    }
    if (std::fabs(v[15] - 1) > kRigid) {
        why = "the matrix is not a rigid view times the projection";
        return std::nullopt;
    }
    if (ue3reticle::Dot(axes[2], d.cleanForward) < std::cos(45.0 * 3.14159265358979323846 / 180.0)) {
        why = "the camera faces more than 45 degrees away from the view drawn last";
        return std::nullopt;
    }
    // The axes are orthonormal, so the bottom row's -dot(eye, axis) gives the eye.
    Vec3 eye{0, 0, 0};
    for (int col = 0; col < 3; ++col) {
        eye.x -= v[12 + col] * axes[col].x;
        eye.y -= v[12 + col] * axes[col].y;
        eye.z -= v[12 + col] * axes[col].z;
    }
    Vec3 drawn[3];
    for (int i = 0; i < 3; ++i) {
        drawn[i] = {0, 0, 0};
        for (int j = 0; j < 3; ++j) {
            drawn[i].x += d.turn[i][j] * axes[j].x;
            drawn[i].y += d.turn[i][j] * axes[j].y;
            drawn[i].z += d.turn[i][j] * axes[j].z;
        }
        eye.x += d.move[i] * axes[i].x;
        eye.y += d.move[i] * axes[i].y;
        eye.z += d.move[i] * axes[i].z;
    }
    return Multiply(View(eye, drawn), p);
}

}  // namespace uht::ue3hud
