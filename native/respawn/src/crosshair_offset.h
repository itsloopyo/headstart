// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>

#include "view_types.h"

namespace uht::respawn {

// One main view before and after the head pose, in Source's frame.
struct FramePose {
    Vec3 cleanOrigin, posedOrigin;  // inches
    Rot cleanAngles, posedAngles;
    double fovDeg = 0;  // horizontal
};

// Where the crosshair goes, in pixels from the centre of a `width` by
// `height` frame, y down: onto the point `reachCm` along the clean aim as the
// posed view draws it. With that point behind the posed view there is no place
// on the picture the gun points at, so it goes four frames off the picture
// until the head turns back.
std::array<float, 2> CrosshairOffset(const FramePose& frame, double reachCm, float width, float height);

}  // namespace uht::respawn
