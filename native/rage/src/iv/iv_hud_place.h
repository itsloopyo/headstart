// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include <cameraunlock/rendering/hud_frame.h>

#include "hud_shape.h"
#include "screen_aim.h"

// GTA IV's and Max Payne 3's crosshair is placed as fractions of the screen, 0 to 1
// from the top left (iv_discovery.h FindReticlePoint, FindCrosshairLayout). A fraction
// has no shape of its own, and neither the game's code read so far nor a run settles
// how the HUD lays one on a screen of another shape than the 16:9 its crosshair was
// fitted at: stretched over the screen, or held at 16:9 in its middle. Nor is it read
// whether the game's own aim runs through the fraction as a fraction of the picture.
// So the fractions are placed only while 16:9, the drawn picture and the window are
// one shape (hud_shape.h), where every centred scaling lays them over the picture alike.
namespace uht::rage::iv::hud {

namespace rendering = ::cameraunlock::rendering;

inline constexpr double kFittedWidth = 16, kFittedHeight = 9;

// Why a crosshair cannot be placed on a `screenWidth` x `screenHeight` window around a
// picture drawn with these half-angle tangents, or empty when it can.
inline std::string FractionsUnsettled(double tanX, double tanY, double screenWidth, double screenHeight) {
    return ::uht::hud::UnknownScalingUnsettled(kFittedWidth, kFittedHeight, tanX / tanY, screenWidth, screenHeight);
}

// Where the crosshair the game puts at `p` goes for the clean aim through it, which
// meets the world `distanceM` out, to be seen from the drawn eye. Exact while
// FractionsUnsettled is empty, so the picture fills the screen; elsewhere only as
// near as the fractions' unknown scaling allows. Nothing when the point lies behind
// the drawn view.
inline std::optional<::uht::rage::reticle::ScreenPoint> Place(const ::uht::rage::reticle::Lens& clean,
                                                              const ::uht::rage::reticle::Lens& drawn,
                                                              ::uht::rage::reticle::ScreenPoint p, double distanceM) {
    const rendering::DrawnPicture screen = rendering::FullPicture(1, 1);
    const rendering::HudSpace fractions{1, 1, 0, 0, false, rendering::HudScaleMode::Stretch};
    const rendering::NdcPoint from = rendering::HudToNdc({p.x, p.y}, screen, fractions);
    const auto moved = ::uht::rage::reticle::Moved(clean, drawn, {0.5 + from.x / 2, 0.5 - from.y / 2}, distanceM);
    if (!moved) return std::nullopt;
    const rendering::HudPoint at = rendering::NdcToHud({2 * moved->x - 1, 1 - 2 * moved->y}, screen, fractions);
    return ::uht::rage::reticle::ScreenPoint{at.x, at.y};
}

}  // namespace uht::rage::iv::hud
