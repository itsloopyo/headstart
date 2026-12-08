// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

// Rigid transforms (a rotation, perhaps with a reflection, and a translation)
// and the views the game's packed camera constants hold.
namespace uht::criterion::rigid {

// A rigid transform taking a point p to R p + t (column vectors), metres.
struct Rigid {
    double r[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    double t[3] = {0, 0, 0};
};

inline double Dot3(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

inline void Cross3(const double a[3], const double b[3], double out[3]) {
    const double x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    out[0] = x;
    out[1] = y;
    out[2] = z;
}

inline double Det3(const double r[9]) {
    return r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) + r[2] * (r[3] * r[7] - r[4] * r[6]);
}

// a * b: b first, then a.
inline Rigid Compose(const Rigid& a, const Rigid& b) {
    Rigid out;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) out.r[i * 3 + j] = a.r[i * 3] * b.r[j] + a.r[i * 3 + 1] * b.r[3 + j] + a.r[i * 3 + 2] * b.r[6 + j];
        out.t[i] = a.r[i * 3] * b.t[0] + a.r[i * 3 + 1] * b.t[1] + a.r[i * 3 + 2] * b.t[2] + a.t[i];
    }
    return out;
}

// The inverse of a transform whose R is orthonormal (a reflection included).
inline Rigid Inverse(const Rigid& a) {
    Rigid out;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out.r[i * 3 + j] = a.r[j * 3 + i];
    for (int i = 0; i < 3; ++i) out.t[i] = -(out.r[i * 3] * a.t[0] + out.r[i * 3 + 1] * a.t[1] + out.r[i * 3 + 2] * a.t[2]);
    return out;
}

inline double Length3(const double v[3]) { return std::sqrt(Dot3(v, v)); }

// Makes R's rows orthonormal (Gram-Schmidt, first row kept in direction, the
// handedness kept). False when a row is too short or two are parallel.
inline bool Orthonormalise(double r[9]) {
    double* a = r;
    double* b = r + 3;
    double* c = r + 6;
    const double sign = Det3(r) < 0 ? -1.0 : 1.0;
    const double la = Length3(a);
    if (!(la > 1e-6)) return false;
    for (int i = 0; i < 3; ++i) a[i] /= la;
    const double ab = Dot3(a, b);
    for (int i = 0; i < 3; ++i) b[i] -= ab * a[i];
    const double lb = Length3(b);
    if (!(lb > 1e-6)) return false;
    for (int i = 0; i < 3; ++i) b[i] /= lb;
    double n[3];
    Cross3(a, b, n);
    for (int i = 0; i < 3; ++i) n[i] *= sign;
    if (Dot3(n, c) <= 0) return false;
    for (int i = 0; i < 3; ++i) c[i] = n[i];
    return true;
}

// The view's transform (world to view: x right, y up, z ahead) from a packed
// ViewProjectionModified of scales sx, sy. False when it is not one.
inline bool FromPacked(const float p[16], double sx, double sy, Rigid& view) {
    const double d[3] = {sx, sy, 1.0};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) view.r[r * 3 + c] = p[r * 4 + c] / d[r];
        view.t[r] = p[r * 4 + 3] / d[r];
    }
    for (int i = 0; i < 9; ++i)
        if (!std::isfinite(view.r[i])) return false;
    if (!Orthonormalise(view.r)) return false;
    return std::isfinite(view.t[0]) && std::isfinite(view.t[1]) && std::isfinite(view.t[2]);
}

// The row-vector 4x4 the projection code poses with (view to the new view,
// p_new = p_view * h) of the column-vector transform `t`.
inline void ToRowMatrix(const Rigid& t, float h[16]) {
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) h[j * 4 + i] = static_cast<float>(t.r[i * 3 + j]);
        h[12 + i] = static_cast<float>(t.t[i]);
    }
    h[3] = h[7] = h[11] = 0.0f;
    h[15] = 1.0f;
}

// And back.
inline Rigid FromRowMatrix(const float h[16]) {
    Rigid t;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) t.r[i * 3 + j] = h[j * 4 + i];
        t.t[i] = h[12 + i];
    }
    return t;
}

}  // namespace uht::criterion::rigid
