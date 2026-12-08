// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <numbers>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

namespace uht::pdb {

struct ScreenPoint {
    double x = 0, y = 0;  // 0 at the left and top edges, 1 at the right and bottom
};

inline Vec3 Forward(const Rot& rotation) {
    namespace ue = ::cameraunlock::unreal;
    const ue::FVector f = ue::QuatRotateVec(ue::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll), {1, 0, 0});
    return {f.X, f.Y, f.Z};
}

// Where `point` lands in a view from `location` along `rotation`, drawn with a
// horizontal field of view of `hfovDeg` at width / height `aspect`. Nothing
// when the point is level with the eye or behind it.
inline std::optional<ScreenPoint> ProjectToScreen(const Vec3& point, const Vec3& location, const Rot& rotation, double hfovDeg,
                                                  double aspect) {
    namespace rendering = ::cameraunlock::rendering;
    const double halfWidth = std::tan(hfovDeg * std::numbers::pi / 360.0);
    const double halfHeight = halfWidth / aspect;
    const std::optional<rendering::NdcPoint> ndc = rendering::ProjectPointToNdc(
        {point.x, point.y, point.z}, {location.x, location.y, location.z},
        ::cameraunlock::unreal::FRotator{rotation.pitch, rotation.yaw, rotation.roll}, halfWidth, halfHeight, {0, 0});
    if (!ndc) return std::nullopt;
    return ScreenPoint{0.5 + 0.5 * ndc->x, 0.5 - 0.5 * ndc->y};
}

// Where, in a layer drawn onto a screen `aspect` wide to 1 high through a
// pincushion warp, sits what the warp shows at screen point `p`. The warp draws
// the middle 1 / (1 + curve) the size and the corners where they are: the layer
// point is p's offset from the middle scaled by 1 + curve * (1 - r^2 / c^2),
// with r that offset and c the middle to a corner, in screen heights.
inline ScreenPoint ThroughPincushion(const ScreenPoint& p, double curve, double aspect) {
    const double dx = p.x - 0.5, dy = p.y - 0.5;
    const double r2 = dx * aspect * dx * aspect + dy * dy, c2 = 0.25 * (aspect * aspect + 1);
    const double scale = 1 + curve - curve * r2 / c2;
    return {0.5 + dx * scale, 0.5 + dy * scale};
}

}  // namespace uht::pdb
