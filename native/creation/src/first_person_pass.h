// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "creation_discovery.h"
#include "node_math.h"

// Fallout 4 draws the arms and the held weapon in a pass of their own, through
// a NiCamera the render setup gives the drawn view's rotation and a frustum at
// the arms' FOV. That starts out as the world's FOV; the profile's weapon note
// says how the code lets the two part. Through a wider frustum a
// head turn moves the weapon across the screen less far than the world,
// through a narrower one further. The pass's camera is turned so that the
// clean aim, on which the weapon stands, lands where the world's projection
// puts it, as cameraunlock-core viewmodel::WeaponTurn turns a weapon drawn at
// a FOV of its own.
namespace uht::creation::first_person {

// The rotation, stored as `o` says, for the camera of a pass drawn through a
// frustum `ratio` times as wide (in half-angle tangent) as the world's, when
// the world is drawn at `drawn` and the game aims along `clean`: `drawn`
// turned by the shortest arc that takes the clean aim, seen from the drawn
// view, to the direction the pass's frustum must see it at. False, with `out`
// untouched, when the clean aim is not in front of the drawn view.
inline bool PassRotation(const double clean[3][3], const double drawn[3][3], Orientation o, double ratio, double out[3][3]) {
    double aimWorld[3], d[3][3];
    Axis(clean, o, 0, aimWorld);
    for (int i = 0; i < 3; ++i) Axis(drawn, o, i, d[i]);
    // The clean aim in the drawn view's own frame: forward, up, right.
    double a[3];
    for (int i = 0; i < 3; ++i) a[i] = aimWorld[0] * d[i][0] + aimWorld[1] * d[i][1] + aimWorld[2] * d[i][2];
    if (!(a[0] > 0.05)) return false;
    double w[3] = {a[0], a[1] * ratio, a[2] * ratio};
    const double wl = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    const double al = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    for (int i = 0; i < 3; ++i) {
        w[i] /= wl;
        a[i] /= al;
    }
    // Rodrigues' shortest arc: arc * a = w.
    const double v[3] = {a[1] * w[2] - a[2] * w[1], a[2] * w[0] - a[0] * w[2], a[0] * w[1] - a[1] * w[0]};
    const double k = 1.0 / (1.0 + a[0] * w[0] + a[1] * w[1] + a[2] * w[2]);
    const double vx[3][3] = {{0, -v[2], v[1]}, {v[2], 0, -v[0]}, {-v[1], v[0], 0}};
    double arc[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double sq = 0;
            for (int n = 0; n < 3; ++n) sq += vx[i][n] * vx[n][j];
            arc[i][j] = (i == j ? 1.0 : 0.0) + vx[i][j] + sq * k;
        }
    // The pass's axis i is sum_j arc[i][j] * drawn axis j, so that a point the
    // drawn view sees along a is seen by the pass along arc * a = w.
    for (int i = 0; i < 3; ++i) {
        const cu::FVector axis{arc[i][0] * d[0][0] + arc[i][1] * d[1][0] + arc[i][2] * d[2][0],
                               arc[i][0] * d[0][1] + arc[i][1] * d[1][1] + arc[i][2] * d[2][1],
                               arc[i][0] * d[0][2] + arc[i][1] * d[1][2] + arc[i][2] * d[2][2]};
        SetAxis(out, o, i, axis);
    }
    return true;
}

}  // namespace uht::creation::first_person
