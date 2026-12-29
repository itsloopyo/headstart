// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include <cameraunlock/rendering/hud_frame.h>

#include "cry_aim.h"

// Where a CryEngine game's crosshair goes in its HUD's own units, through
// cameraunlock-core's hud_frame.h, so it lands on the shot at every screen shape.
// The 3D picture fills the screen: `ratio` is the drawn camera's width over height.
namespace uht::cry::hud {

namespace rendering = ::cameraunlock::rendering;

// `clean` and `tracked` are CCamera matrices (row-major 3x4, columns right,
// forward, up, position). `fovRadians` is the vertical field of view and `ratio`
// the width-to-height ratio, both off the camera drawn.
//
// The clean aim's offset from the centre of the HUD's pixel space, right and down,
// held `margin` pixels inside it: near the view plane the projection runs away
// (89.4 degrees of head turn is 80,000 px off screen). Only for a space the picture and the screen share
// the shape of (hud_shape.h UnknownScalingUnsettled), which the picture fills.
inline aim::Offset CursorOffset(const float clean[12], const float tracked[12], float hudWidth, float hudHeight, float fovRadians,
                                float ratio, float margin) {
    const float tanHalfV = std::tan(fovRadians * 0.5f);
    const float tanHalfH = tanHalfV * ratio;
    const std::optional<rendering::NdcPoint> ndc =
        rendering::ProjectOffsetToNdc({clean[1], clean[5], clean[9]}, aim::BasisOf(tracked), tanHalfH, tanHalfV, aim::kInFront);
    aim::Offset out;
    if (!ndc) return out;
    const rendering::HudSpace space{hudWidth, hudHeight, 0, 0, false, rendering::HudScaleMode::Stretch};
    const rendering::HudPoint at = rendering::NdcToHud(*ndc, rendering::FullPicture(hudWidth, hudHeight), space);
    const float halfW = hudWidth * 0.5f, halfH = hudHeight * 0.5f;
    out.dx = std::clamp(static_cast<float>(at.x) - halfW, -(halfW - margin), halfW - margin);
    out.dy = std::clamp(static_cast<float>(at.y) - halfH, -(halfH - margin), halfH - margin);
    out.inFront = true;
    return out;
}

// Where a crosshair of the game's goes inside a VR headset, in the HUD's own units. The aim is at `x` and `y` of the HUD's panel,
// 0 to 1 from its top left. The mark in each eye is there in a `dot`'s place, as far away as what is aimed at: on the panel a dot
// would be one more, to one side of that in each eye. So it goes out of the picture. The others are held `margin` inside it.
inline std::array<float, 2> OnThePanel(bool dot, float x, float y, float width, float height, float margin) {
    if (dot) return {-width, -height};
    return {std::clamp(x * width, margin, std::max(margin, width - margin)), std::clamp(y * height, margin, std::max(margin, height - margin))};
}

// A point of a Flash stage, fractions of its width across and of its height down.
struct StagePoint {
    float x = 0, y = 0;
};

// Where a Flash reticle resting at `rest` on `stage` goes for the aim through its
// rest in the clean picture to land on it in the tracked one. The stage's units are
// its fractions times its width and height. Held inside the screen; empty once the
// aim is behind the tracked view.
inline std::optional<StagePoint> FlashReticlePlace(const float clean[12], const float tracked[12], float fovRadians, float ratio,
                                                   StagePoint rest, const rendering::HudSpace& stage) {
    const rendering::DrawnPicture screen = rendering::FullPicture(ratio, 1);
    const rendering::NdcPoint from = rendering::HudToNdc({rest.x * stage.width, rest.y * stage.height}, screen, stage);
    const aim::Point p = aim::AimPoint(clean, tracked, static_cast<float>(0.5 + from.x * 0.5), static_cast<float>(0.5 - from.y * 0.5),
                                       fovRadians, ratio);
    if (!p.inFront) return std::nullopt;
    const rendering::HudPoint at = rendering::NdcToHud({2.0 * p.x - 1, 1 - 2.0 * p.y}, screen, stage);
    return StagePoint{static_cast<float>(at.x / stage.width), static_cast<float>(at.y / stage.height)};
}

}  // namespace uht::cry::hud
