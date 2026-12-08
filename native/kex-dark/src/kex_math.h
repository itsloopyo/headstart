// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The remaster keeps the Dark Engine's camera as it was: 16-bit bank, pitch
// and heading, turned heading first, z up, feet. Its renderer builds the view
// from them by the same three single-axis turns in the same order (read off
// r_set_view_position in SystemShock2Remastered.exe), and the port's in-game
// pose checks (system-shock-2-25th-anniversary-remaster-headtracking's
// notes, "Verified in game, 2026-09-20") found +heading turning left,
// +pitch looking down and 0.98 units for 0.30 m. So the arithmetic is the
// Dark Engine backend's.
#include "../../dark/src/dark_math.h"

namespace uht::kexdark {

using dark::Angles;
using dark::Axes;
using dark::V3;

// Where a world point shows on the drawn screen, in pixels from its top left,
// for a screen whose centre is (cx, cy); `atInfinity` takes `point` as a
// direction instead. `zoom` and `ratio` are the 3D library's, as the frustum
// it draws with takes them: 1 / zoom wide either side of the centre and
// height * ratio / (width * zoom) high. False when the point is behind the view
// or on its plane.
inline bool OnScreen(const V3& point, bool atInfinity, const V3& eye, const Angles& angles, double zoom, double ratio, double cx,
                     double cy, double& x, double& y) {
    if (!(zoom > 0) || !(ratio > 0)) return false;
    const Axes d = dark::AxesOf(angles);
    const V3 v = atInfinity ? point : point - eye;
    const double forward = dark::Dot(v, d.forward);
    if (!(forward > 0.01 * dark::Length(v))) return false;
    x = cx - dark::Dot(v, d.left) / forward * zoom * cx;
    y = cy - dark::Dot(v, d.up) / forward * zoom * cx / ratio;
    return true;
}

}  // namespace uht::kexdark
