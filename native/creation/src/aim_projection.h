// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "node_math.h"

// Where the clean camera's lines of sight fall on the tracked view, as
// normalised device coordinates: x right and y up, -1 to 1 across the
// frustum. `right` and `top` are the tangents of the frustum's half angles.
namespace uht::creation {

// The world direction `ndcX, ndcY` points along through `camera`.
inline void RayThrough(const Transform& camera, Orientation o, double right, double top, double ndcX, double ndcY,
                       double out[3]) {
    double f[3], u[3], r[3];
    Axis(camera.rot, o, 0, f);
    Axis(camera.rot, o, 1, u);
    Axis(camera.rot, o, 2, r);
    for (int k = 0; k < 3; ++k) out[k] = f[k] + u[k] * ndcY * top + r[k] * ndcX * right;
}

// `dir` (world) seen through `camera`; false when it points behind it.
inline bool ProjectDirection(const Transform& camera, Orientation o, double right, double top, const double dir[3],
                             double& ndcX, double& ndcY) {
    double f[3], u[3], r[3];
    Axis(camera.rot, o, 0, f);
    Axis(camera.rot, o, 1, u);
    Axis(camera.rot, o, 2, r);
    const double df = f[0] * dir[0] + f[1] * dir[1] + f[2] * dir[2];
    if (df < 0.01 || right <= 0 || top <= 0) return false;
    ndcX = (r[0] * dir[0] + r[1] * dir[1] + r[2] * dir[2]) / df / right;
    ndcY = (u[0] * dir[0] + u[1] * dir[1] + u[2] * dir[2]) / df / top;
    return true;
}

// The same through a camera whose frustum ends at these tangents (left, right, up, down), and need not be centred.
inline bool ProjectBetween(const Transform& camera, Orientation o, const float edges[4], const double dir[3], double& ndcX, double& ndcY) {
    double x = 0, y = 0;
    if (!ProjectDirection(camera, o, 1, 1, dir, x, y)) return false;
    ndcX = 2 * (x - edges[0]) / (edges[1] - edges[0]) - 1;
    ndcY = 2 * (y - edges[3]) / (edges[2] - edges[3]) - 1;
    return true;
}

// Where the clean aim, the clean camera's forward, sits on the tracked view.
inline bool AimOnView(const Transform& clean, const Transform& tracked, Orientation o, double right, double top,
                      double& ndcX, double& ndcY) {
    double aim[3];
    RayThrough(clean, o, right, top, 0, 0, aim);
    return ProjectDirection(tracked, o, right, top, aim, ndcX, ndcY);
}

// A camera's worldToCam (applied to a column [p, 1]) built for `from`, made
// to stand at `to`: a point is first carried to where it sits relative to
// `from` as it sat relative to `to`.
inline void RebaseWorldToCam(const float in[4][4], const Transform& from, const Transform& to, Orientation o,
                             float out[4][4]) {
    double linear[3][3], carried[3];
    for (int j = 0; j < 3; ++j) {
        const double axis[3] = {j == 0 ? 1.0 : 0.0, j == 1 ? 1.0 : 0.0, j == 2 ? 1.0 : 0.0};
        double local[3], image[3];
        RotateInverse(to.rot, o, axis, local);
        Rotate(from.rot, o, local, image);
        for (int i = 0; i < 3; ++i) linear[i][j] = image[i];
    }
    double local[3];
    RotateInverse(to.rot, o, to.t, local);
    Rotate(from.rot, o, local, carried);
    const double shift[3] = {from.t[0] - carried[0], from.t[1] - carried[1], from.t[2] - carried[2]};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j)
            out[i][j] = static_cast<float>(in[i][0] * linear[0][j] + in[i][1] * linear[1][j] + in[i][2] * linear[2][j]);
        out[i][3] = static_cast<float>(in[i][0] * shift[0] + in[i][1] * shift[1] + in[i][2] * shift[2] + in[i][3]);
    }
}

// Whether a ray is `camera`'s own view axis: it starts at the eye, to half a
// unit, and runs along the forward, to a tenth of a degree. Fallout 4 casts
// what can be activated along that ray
// (fallout-4-headtracking src/hooks/collision_math.h).
inline bool IsViewAxisRay(const float origin[3], const float direction[3], const Transform& camera, Orientation o) {
    const double d[3] = {origin[0] - camera.t[0], origin[1] - camera.t[1], origin[2] - camera.t[2]};
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.25) return false;
    double f[3];
    Axis(camera.rot, o, 0, f);
    return direction[0] * f[0] + direction[1] * f[1] + direction[2] * f[2] >= 0.9999985;
}

}  // namespace uht::creation
