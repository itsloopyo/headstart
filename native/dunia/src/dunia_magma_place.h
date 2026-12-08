// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#include <cameraunlock/rendering/hud_frame.h>

#include "hud_shape.h"

// Where Far Cry 2's crosshair goes on its Magma HUD's canvas (dunia_magma_discovery.h),
// through cameraunlock-core's hud_frame.h.
namespace uht::dunia::magma {

// The canvas is stretched over the picture, x and y apart. Measured in game on
// 2026-11-06 (build n2-dunia-old 9f6848a, pistol, hotel wall): at 4:3 (768x576, the
// 1024 by 768 canvas) head yaw 25 moved the crosshair -233 px against -233 for a
// stretch; at 16:9 (1024x576, the 16:10 1280 by 800 canvas) yaw 25, pitch +12 and
// pitch -13 moved it 311.5, 142 and 154 px against 311.2, 141.8 and 154.1 for a
// stretch, where one scale for both axes (fitted by height, by width, shown whole or
// cropped) is 11% off on one of them. Both were in windows the picture filled.
//
// The crosshair's place, x right and y down from the canvas's middle in its units,
// for `at`, a point of the drawn picture with x right and y down, 1 at its edge
// (reticle::AimOnDrawn). Held to the canvas's edge.
inline std::array<double, 2> CanvasPlace(const std::array<float, 2>& at, double width, double height) {
    namespace rendering = ::cameraunlock::rendering;
    const rendering::HudSpace canvas{width, height, -width / 2, -height / 2, false, rendering::HudScaleMode::Stretch};
    const rendering::HudPoint p = rendering::NdcToHud({at[0], -at[1]}, rendering::FullPicture(width, height), canvas);
    return {std::clamp(p.x, -width / 2, width / 2), std::clamp(p.y, -height / 2, height / 2)};
}

// Why the canvas cannot be placed by CanvasPlace, or empty when it can. The stretch
// was measured where the picture filled the window; with a picture of another shape
// (bars at its sides or above it), whether the canvas is stretched over the picture or
// over the window is not known. `pictureShape` is the drawn view's width over height.
inline std::string PictureUnsettled(double pictureShape, double screenWidth, double screenHeight) {
    if (!(screenWidth > 0) || !(screenHeight > 0)) return "the game window's size does not read";
    if (hud::SameShape(pictureShape, screenWidth / screenHeight)) return {};
    char why[256];
    std::snprintf(why, sizeof why,
                  "the %.3f:1 picture does not fill the %.0fx%.0f window, and whether the HUD is stretched over the picture or "
                  "the window is not known",
                  pictureShape, screenWidth, screenHeight);
    return why;
}

}  // namespace uht::dunia::magma
