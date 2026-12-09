// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where the clean aim lands in the view drawn along the head, for a backend
// that has the clean and the drawn rotation but not both fields of view
// (aim_marker_overlay.h PublishAimMarker). The aim is the point the clean view's
// forward hits where the backend can cast for it, else that forward as a
// direction, which a lean does not move across the view.
namespace uht::view::marker {

// The field of view a frame is drawn at: the tangent of half the angle across
// the screen's height (`vertical`) or its width. The other axis follows from
// the back buffer's shape when the marker is drawn.
struct Lens {
    double tanHalf = 0;
    bool vertical = true;
};

// The clean aim in the view drawn along `drawn`: across over forward and up
// over forward, x right and y up. Nothing when it points level with the eye
// or behind it.
struct Slope {
    double x = 0, y = 0;
};

inline std::optional<Slope> AimInView(const Rot& clean, const Rot& drawn) {
    namespace cu = ::cameraunlock::unreal;
    namespace rendering = ::cameraunlock::rendering;
    const cu::FVector aim = cu::QuatRotateVec(cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), {1, 0, 0});
    // A tenth of the depth is far off any screen, and keeps the divide finite.
    const std::optional<rendering::NdcPoint> s =
        rendering::ProjectOffsetToNdc(aim, rendering::ViewBasisFromRotator({drawn.pitch, drawn.yaw, drawn.roll}), 1, 1, {0.1, 0});
    if (!s) return std::nullopt;
    return Slope{s->x, s->y};
}

// A point in the world, from an eye at `eye` looking along `drawn`: what the
// clean aim hits, which a lean moves across the view as the shot does.
inline std::optional<Slope> PointInView(const Vec3& eye, const Rot& drawn, const Vec3& point) {
    namespace rendering = ::cameraunlock::rendering;
    const std::optional<rendering::NdcPoint> s = rendering::ProjectPointToNdc(
        {point.x, point.y, point.z}, {eye.x, eye.y, eye.z}, ::cameraunlock::unreal::FRotator{drawn.pitch, drawn.yaw, drawn.roll}, 1, 1,
        {0, 0.1});
    if (!s) return std::nullopt;
    return Slope{s->x, s->y};
}

// Where `aim` lands on a `width` by `height` back buffer seen through `lens`,
// in pixels from its top left.
struct Pixel {
    double x = 0, y = 0;
};

inline Pixel OnScreen(const Slope& aim, const Lens& lens, double width, double height) {
    const double tanX = lens.vertical ? lens.tanHalf * width / height : lens.tanHalf;
    const double tanY = lens.vertical ? lens.tanHalf : lens.tanHalf * height / width;
    return {(0.5 + 0.5 * aim.x / tanX) * width, (0.5 - 0.5 * aim.y / tanY) * height};
}

// `p`, a point on a `width` by `height` GUI canvas laid over a picture
// `aspect` wide to 1 high by its height and centred (as OnScreen places by),
// moved by `map`, which takes and answers a point on the picture from 0 to 1
// across (`x`) and down (`y`). A 1920 by 1080 canvas on a 32:9 picture reaches
// 960 canvas pixels past each side, so its own 0 to 1 is not the picture's.
template <class Map>
Pixel ThroughPicture(Pixel p, double width, double height, double aspect, Map&& map) {
    const double across = aspect * height;
    const Pixel moved = map(Pixel{0.5 + (p.x - width / 2.0) / across, p.y / height});
    return {width / 2.0 + (moved.x - 0.5) * across, moved.y * height};
}

}  // namespace uht::view::marker
