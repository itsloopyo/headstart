// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "fb_math.h"

// The arithmetic of the HUD's aiming marks, with no game in it. Places on screen are in halves of the screen from its
// middle, x to the right and y up, so a mark is moved alike however the HUD is scaled onto the screen.
namespace uht::frostbite::hud {

struct Place {
    double x = 0, y = 0;
};

// The picture a frame is drawn at: its vertical FOV in radians and its width over its height.
struct Picture {
    double fovY = 0;
    double shape = 0;
};

// Where a mark goes that the drawn view has no place for: well off the screen.
inline constexpr Place kOffScreen{4, 4};

// How far a mark in the middle of the screen moves to stay on what the clean camera looks at, `distance` metres away
// (infinity where it looks at nothing), once the frame is drawn from `drawn`.
inline Place MarkShift(const Camera& clean, const Camera& drawn, const Picture& picture, double distance) {
    const double tanY = std::tan(picture.fovY / 2);
    Place p;
    // The game's x axis points right, which nd::Reproject takes as a negative first entry.
    if (!nd::Reproject(clean, drawn, -1 / (tanY * picture.shape), 1 / tanY, distance, p.x, p.y)) return kOffScreen;
    return p;
}

// Half a mark's size at most. The persistent dot is 12 by 5 of a 1920 by 1080 layout.
inline constexpr double kMostHalfSize = 0.1;
// How far off the middle a mark may be, in units of its layout: the game rounds its place to a whole one.
inline constexpr double kOffMiddle = 1.5;

// Whether a block at `position` with its `pivot`, drawn through the 4x4 `parent` (rows times columns, row vectors), is a
// mark in the middle of the screen: flat on the screen, its pivot on the screen's middle, and small.
inline bool IsCentreMark(const float* parent, const float* position, const float* pivot) {
    const float* m = parent;
    // A layout set in the world has a depth that changes across it.
    if (m[3] != 0 || m[7] != 0) return false;
    const double x = position[0] + pivot[0], y = position[1] + pivot[1], z = position[2] + pivot[2];
    const double w = z * m[11] + m[15];
    if (!(w > 0)) return false;
    const double acrossX = std::fabs(m[0] / w), acrossY = std::fabs(m[5] / w);
    if (!(pivot[0] > 0) || !(pivot[1] > 0) || pivot[0] * acrossX > kMostHalfSize || pivot[1] * acrossY > kMostHalfSize) return false;
    return std::fabs((x * m[0] + y * m[4] + z * m[8] + m[12]) / w) <= kOffMiddle * acrossX &&
           std::fabs((x * m[1] + y * m[5] + z * m[9] + m[13]) / w) <= kOffMiddle * acrossY;
}

// `matrix`, 4x4 for row vectors, with everything drawn through it moved by `by`, into `out`.
inline void Moved(const float* matrix, const Place& by, float* out) {
    for (int row = 0; row < 4; ++row) {
        const float* from = matrix + 4 * row;
        float* to = out + 4 * row;
        to[0] = static_cast<float>(from[0] + by.x * from[3]);
        to[1] = static_cast<float>(from[1] + by.y * from[3]);
        to[2] = from[2];
        to[3] = from[3];
    }
}

}  // namespace uht::frostbite::hud
