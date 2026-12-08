// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

#include "discover.h"

// Where the game's crosshair goes so it sits on the shot under the drawn view, in the
// units the HUD script's eyetracking_set_reticle_offset takes (discover.h Reticle), with
// no game in it, so the tests can hold it to every screen shape.
namespace uht::ctg::reticle {

struct Offset {
    float x = 0, y = 0;
};

// The drawn view against the game's clean one: `turn[i][j]` is drawn row i (right, up,
// forward) along clean row j, and `move` is the eye's move along the clean rows, in the
// render camera's units (metres). The shot goes down the clean camera's middle, which is
// taken to hit `distanceM` ahead. `fovDeg` is the FOV the frame is drawn at, and the
// screen is `screenWidth` x `screenHeight`. The point is projected as the game projects
// a world point for its HUD (its world-to-screen and projection functions,
// SaintsRow_DX12.exe +0x1B15910 and +0x13B71D0, 2026-12-04 install): the FOV is the
// vertical one at the canvas's shape or wider, and narrower than that the horizontal
// one is kept; below `narrowBelow` the clip space is shrunk by the screen's shape over
// the canvas's, and it is held to the screen's edges. It is then scaled to the canvas as
// the game's own placement does (discover.h Reticle compute). Fills `why` and returns
// nothing when the point cannot be placed.
inline std::optional<Offset> Place(const float (&turn)[3][3], const float (&move)[3], double distanceM, double fovDeg, double screenWidth,
                                   double screenHeight, const found::Reticle& c, std::string& why) {
    if (!(screenWidth > 0 && screenHeight > 0)) {
        why = "the screen's size reads " + std::to_string(screenWidth) + "x" + std::to_string(screenHeight);
        return std::nullopt;
    }
    if (!(fovDeg > 0 && fovDeg < 180)) {
        why = "the FOV reads " + std::to_string(fovDeg) + " degrees";
        return std::nullopt;
    }
    const double aim[3] = {-move[0], -move[1], distanceM - move[2]};
    double d[3];
    for (int i = 0; i < 3; ++i) d[i] = turn[i][0] * aim[0] + turn[i][1] * aim[1] + turn[i][2] * aim[2];
    if (!(d[2] > 0)) {
        why = "the shot's point is not ahead of the drawn view";
        return std::nullopt;
    }
    const double shape = screenWidth / screenHeight;
    const double canvasShape = static_cast<double>(c.canvasWidth) / c.canvasHeight;
    const double halfTan = std::tan(fovDeg * 3.14159265358979323846 / 360.0);
    const double verticalHalfTan = shape < canvasShape ? halfTan * canvasShape / shape : halfTan;
    double ndc[2] = {d[0] / d[2] / (shape * verticalHalfTan), d[1] / d[2] / verticalHalfTan};
    for (double& v : ndc) {
        if (shape < c.narrowBelow) v *= shape / canvasShape;
        v = std::clamp(v, -1.0, 1.0);
    }
    double width = c.canvasWidth, height = c.canvasHeight;
    if (shape < c.narrowBelow) height = c.canvasWidth / shape;
    else if (shape > c.wideAbove) width = c.canvasHeight * shape;
    return Offset{static_cast<float>(width * 0.5 * ndc[0]), static_cast<float>(height * c.yScale * ndc[1])};
}

}  // namespace uht::ctg::reticle
