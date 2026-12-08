// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdio>
#include <string>

// For a HUD whose scaling onto the screen neither the running game tells nor a
// measurement at more than one screen shape settles. Its design rectangle can be
// placed on, through cameraunlock-core's hud_frame.h, only while it, the drawn 3D
// picture and the screen are one shape: then the picture fills the screen and every
// centred scaling (stretch, fit by height or width, show all, no border) lays the
// HUD over it alike. At any other shape the crosshair has no known place, and the
// backend holds the head pose rather than guess one.
namespace uht::hud {

// Within 1%, so a size rounded to whole pixels (1366x768 against 16:9) is the shape.
inline bool SameShape(double a, double b) { return a > 0 && b > 0 && std::isfinite(a) && std::isfinite(b) && std::fabs(a / b - 1) <= 0.01; }

// Shapes are width over height. Why the three are not one shape, or empty when they are.
inline std::string UnknownScalingUnsettled(double hudWidth, double hudHeight, double pictureShape, double screenWidth, double screenHeight) {
    char why[256];
    if (!(hudWidth > 0) || !(hudHeight > 0) || !std::isfinite(hudWidth) || !std::isfinite(hudHeight)) {
        std::snprintf(why, sizeof why, "the HUD's size reads %gx%g", hudWidth, hudHeight);
        return why;
    }
    if (!(screenWidth > 0) || !(screenHeight > 0)) return "the game window's size does not read";
    const double hud = hudWidth / hudHeight, screen = screenWidth / screenHeight;
    if (SameShape(hud, pictureShape) && SameShape(screen, pictureShape)) return {};
    std::snprintf(why, sizeof why,
                  "the HUD's %gx%g, the %.3f:1 picture and the %.0fx%.0f window are not one shape, and how the HUD is scaled "
                  "onto the screen is not known",
                  hudWidth, hudHeight, pictureShape, screenWidth, screenHeight);
    return why;
}

}  // namespace uht::hud
