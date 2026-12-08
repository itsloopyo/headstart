// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include <cameraunlock/rendering/hud_frame.h>

#include "frame.h"
#include "hud_shape.h"

// Where F.E.A.R. 2's crosshair goes on its HUD movie's stage. The crosshair rests on
// the screen's centre, so the stage is taken as twice that rest across and down. How
// Scaleform GFx 2.1 lays the stage over the screen (its scale mode) is not read: the
// only placing seen, a crosshair resting at (639.75, 360.5) on a 1280x720 stage in
// rig runs whose window was 640x480 around a 640x360 picture, settles neither the
// mode nor where the stage sits against the bars. So the stage is placed on only
// while it, the drawn picture and the window are one shape (hud_shape.h), where every
// centred scaling lays it over the picture alike.
namespace uht::lithtech::flash {

namespace rendering = ::cameraunlock::rendering;

inline rendering::HudSpace StageOf(double restX, double restY) {
    return {2 * restX, 2 * restY, 0, 0, false, rendering::HudScaleMode::Stretch};
}

// Why the crosshair resting at `restX`, `restY` on the stage has no known place on a
// `screenWidth` x `screenHeight` window around a picture of `pictureShape` (width
// over height), or empty when it has.
inline std::string StageUnsettled(double restX, double restY, double pictureShape, double screenWidth, double screenHeight) {
    return uht::hud::UnknownScalingUnsettled(2 * restX, 2 * restY, pictureShape, screenWidth, screenHeight);
}

// Where on the stage the point `at` of the drawn picture lies. Only while
// StageUnsettled is empty, so the picture fills the window.
inline rendering::HudPoint OnStage(const ScreenPoint& at, double restX, double restY, double screenWidth, double screenHeight) {
    return rendering::NdcToHud({2 * at.x - 1, 1 - 2 * at.y}, rendering::FullPicture(screenWidth, screenHeight), StageOf(restX, restY));
}

}  // namespace uht::lithtech::flash
