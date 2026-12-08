// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

// Where the clean aim lands on the drawn screen, for any RAGE game whose
// cameras are rows right, up, back and position in metres (camera_matrix.h).
namespace uht::rage::reticle {

// A point on the screen, 0 to 1 from the top left.
struct ScreenPoint {
    double x = 0, y = 0;
};

// The camera a frame is drawn from: rows right, up, back and position (metres),
// and the tangents of half the field of view across and up.
struct Lens {
    const float* camera = nullptr;
    double tanX = 0, tanY = 0;
};

inline double Dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

inline void Row(const float* m, int row, double out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = m[row * 4 + i];
}

// The direction through `p` of `lens`, unit length, in the game's world.
inline void Through(const Lens& lens, ScreenPoint p, double out[3]) {
    double right[3], up[3], back[3];
    Row(lens.camera, 0, right), Row(lens.camera, 1, up), Row(lens.camera, 2, back);
    const double ax = (2 * p.x - 1) * lens.tanX, ay = (1 - 2 * p.y) * lens.tanY;
    for (int i = 0; i < 3; ++i) out[i] = -back[i] + ax * right[i] + ay * up[i];
    const double n = std::sqrt(Dot(out, out));
    for (int i = 0; i < 3; ++i) out[i] /= n;
}

// Where `p`, seen through `clean`, lands through `drawn`: the point `p` aims at
// `distanceM` out from the clean eye, seen from the drawn eye. Nothing when it
// lies behind the drawn view.
inline std::optional<ScreenPoint> Moved(const Lens& clean, const Lens& drawn, ScreenPoint p, double distanceM) {
    double dir[3];
    Through(clean, p, dir);
    double v[3];
    for (int i = 0; i < 3; ++i) v[i] = clean.camera[12 + i] + dir[i] * distanceM - drawn.camera[12 + i];
    double right[3], up[3], back[3];
    Row(drawn.camera, 0, right), Row(drawn.camera, 1, up), Row(drawn.camera, 2, back);
    const double ahead = -Dot(v, back);
    if (!(ahead > 0.1 * std::sqrt(Dot(v, v)))) return std::nullopt;
    return ScreenPoint{0.5 + 0.5 * Dot(v, right) / ahead / drawn.tanX, 0.5 - 0.5 * Dot(v, up) / ahead / drawn.tanY};
}

}  // namespace uht::rage::reticle
