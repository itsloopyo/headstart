// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include "projection.h"
#include "rigid.h"

// The game culls the city against a frustum record per view, handed to its
// frustum test job (the function the profile's [cull] frustum_job finds):
// the view's world-to-clip matrix (row-vector, as projection.h reads one) and
// eight float4 rows of planes in world space, four planes to a row group,
// laid out by component: rows 0 to 3 are the x, y, z and d of the four side
// planes, rows 4 to 7 those of the near and far planes (each given twice).
// A point p is inside a plane when n . p - d <= 0. Measured in Burnout
// Paradise (Steam build 3645, 2026-11-07): the main view's side planes pass
// through its eye, its far plane is 10000 m and its near 0.15 m out.
//
// The view is drawn from the head, not from where the game culls, so a record
// of the main view is moved onto the drawn view: the same projection with the
// side planes opened by a margin, since the pose the game thread reads is the
// last frame the render thread drew.
namespace uht::criterion::frustum {

inline constexpr int kMatrixFloats = 16;
inline constexpr int kPlaneFloats = 32;

// Whether `vp` is the main view's world-to-clip matrix: a perspective camera
// (projection::IntoClipShape) whose width and height scales differ (the
// cubemap's faces are square) with the main camera's depth constants `a`,
// `b` (clip z = a depth + b). Gives its scales.
inline bool IsMainView(const float vp[kMatrixFloats], double a, double b, double& sx, double& sy) {
    double m[kMatrixFloats];
    for (int i = 0; i < kMatrixFloats; ++i) m[i] = vp[i];
    double ra = 0, rb = 0;
    if (!projection::IntoClipShape(m, sx, sy, ra, rb)) return false;
    if (std::fabs(sx - sy) < 1e-3 * sx) return false;
    // The record's translation row is in world units (thousands of metres),
    // so b reads to a few thousandths.
    return std::fabs(ra - a) <= 1e-4 * std::fabs(a) && std::fabs(rb - b) <= 0.05 * std::fabs(b);
}

// The view (world to view: x right, y up, z depth) of world-to-clip `vp`
// with scales sx, sy: its x, y and w columns, the w column being the depth.
inline bool ViewOf(const float vp[kMatrixFloats], double sx, double sy, rigid::Rigid& view) {
    float packed[16];
    const int columns[3] = {0, 1, 3};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k) packed[r * 4 + k] = vp[k * 4 + columns[r]];
    for (int k = 0; k < 4; ++k) packed[12 + k] = 0.0f;
    return rigid::FromPacked(packed, sx, sy, view);
}

// Plane `i` (0 to 3) of a row group starting at `row`: normal and d.
inline void PlaneAt(const float planes[kPlaneFloats], int row, int i, double n[3], double& d) {
    for (int c = 0; c < 3; ++c) n[c] = planes[(row + c) * 4 + i];
    d = planes[(row + 3) * 4 + i];
}

inline void SetPlane(float planes[kPlaneFloats], int row, int i, const double n[3], double d) {
    for (int c = 0; c < 3; ++c) planes[(row + c) * 4 + i] = static_cast<float>(n[c]);
    planes[(row + 3) * 4 + i] = static_cast<float>(d);
}

// How much a clip scale or a side plane's lateral part shrinks to open a
// half angle of `half` radians by `widenDeg` on its side (held under 89 degrees).
inline double Opening(double half, double widenDeg) {
    constexpr double kRad = 3.14159265358979323846 / 180.0;
    return std::tan(half) / std::tan(std::min(half + widenDeg * kRad, 89.0 * kRad));
}

// The row-vector move from the game's view onto the drawn one, in world terms:
// vp' = move * vp sees from the drawn view what vp sees from the game's.
inline void MoveOntoDrawn(const rigid::Rigid& view, const rigid::Rigid& drawn, float move[16]) {
    rigid::ToRowMatrix(rigid::Compose(rigid::Inverse(view), drawn), move);
}

// The record of the main view moved onto the drawn view: `h` takes a point
// from the game's view to the drawn one (row-vector, as the backend poses
// with), and the side planes open by `widenDeg` on each side. False when the
// record cannot be read; the outputs are then untouched.
inline bool OntoDrawnView(const float vp[kMatrixFloats], const float planes[kPlaneFloats], double sx, double sy, const float h[16],
                          double widenDeg, float vpOut[kMatrixFloats], float planesOut[kPlaneFloats]) {
    rigid::Rigid view;
    if (!ViewOf(vp, sx, sy, view)) return false;
    // drawn (world to the drawn view) = h after view.
    const rigid::Rigid drawn = rigid::Compose(rigid::FromRowMatrix(h), view);
    const double openX = Opening(std::atan(1.0 / sx), widenDeg);
    const double openY = Opening(std::atan(1.0 / sy), widenDeg);
    float out[kPlaneFloats];
    for (int group = 0; group < 2; ++group) {
        const int row = group * 4;
        for (int i = 0; i < 4; ++i) {
            double n[3], d;
            PlaneAt(planes, row, i, n, d);
            // In the game's view: n_v = R n, d_v = d + n_v . t.
            double nv[3];
            for (int r = 0; r < 3; ++r) nv[r] = view.r[r * 3] * n[0] + view.r[r * 3 + 1] * n[1] + view.r[r * 3 + 2] * n[2];
            double dv = d + rigid::Dot3(nv, view.t);
            if (group == 0) {
                // A side plane leans from the depth axis by its half angle:
                // the smaller its lateral part, the wider it lies.
                if (std::fabs(nv[0]) >= std::fabs(nv[1])) nv[0] *= openX;
                else nv[1] *= openY;
                const double length = rigid::Length3(nv);
                if (!(length > 1e-9)) return false;
                for (double& v : nv) v /= length;
                dv /= length;
            }
            // Into the world from the drawn view: n_w = R'^T n_v, d_w = d_v - n_v . t'.
            double nw[3];
            for (int c = 0; c < 3; ++c) nw[c] = drawn.r[c] * nv[0] + drawn.r[3 + c] * nv[1] + drawn.r[6 + c] * nv[2];
            SetPlane(out, row, i, nw, dv - rigid::Dot3(nv, drawn.t));
        }
    }
    for (const float v : out)
        if (!std::isfinite(v)) return false;
    // A point's drawn clip is the game's clip of where the game's view sees
    // what the drawn view sees there: vp' = row(view^-1 * drawn) * vp.
    float move[16];
    MoveOntoDrawn(view, drawn, move);
    projection::Mul(move, vp, vpOut);
    std::copy(out, out + kPlaneFloats, planesOut);
    return true;
}

// The main view's world-to-clip matrix `vp` moved onto the drawn view (as
// OntoDrawnView moves a record's), its field of view opened by `widenDeg` on
// each side: x and y clip scale by the ratio of the half angles' tangents.
// For a reader of the matrix alone, which has no planes to open. False when
// `vp` cannot be read; `out` is then untouched.
inline bool DrawnWidenedMatrix(const float vp[kMatrixFloats], double sx, double sy, const float h[16], double widenDeg,
                               float out[kMatrixFloats]) {
    rigid::Rigid view;
    if (!ViewOf(vp, sx, sy, view)) return false;
    const rigid::Rigid drawn = rigid::Compose(rigid::FromRowMatrix(h), view);
    float move[16], moved[kMatrixFloats];
    MoveOntoDrawn(view, drawn, move);
    projection::Mul(move, vp, moved);
    const double open[2] = {Opening(std::atan(1.0 / sx), widenDeg), Opening(std::atan(1.0 / sy), widenDeg)};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 2; ++c) moved[r * 4 + c] = static_cast<float>(moved[r * 4 + c] * open[c]);
    for (const float v : moved)
        if (!std::isfinite(v)) return false;
    std::copy(moved, moved + kMatrixFloats, out);
    return true;
}

}  // namespace uht::criterion::frustum
