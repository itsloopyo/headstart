// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include <cameraunlock/rendering/world_reprojection.h>

// Where the clean aim lands in the head-tracked picture, as a pixel offset from
// its centre. Only the aim direction is projected, not a point at a guessed
// distance: a 0.3 m lean throws a 30 m bow shot more than 5 degrees off at a
// 3 m guess, where ignoring the parallax costs about half a degree
// (kingdom-come-deliverance-headtracking src/aim_projection.h:26-34).
namespace uht::cry::aim {

namespace rendering = ::cameraunlock::rendering;

// The forward, right and up columns of a CCamera matrix.
inline rendering::ViewBasis BasisOf(const float m[12]) {
    return {{m[1], m[5], m[9]}, {m[0], m[4], m[8]}, {m[2], m[6], m[10]}};
}

// Within a degree or so of the view plane the perspective divide runs away.
constexpr rendering::InFrontRule kInFront{0.01, 0};

struct Offset {
    float dx = 0, dy = 0;  // right and down, in the HUD's pixels
    bool inFront = false;  // false once the aim has passed behind the tracked view plane
};

struct Point {
    float x = 0, y = 0;    // fractions of the frame, across and down, held inside it
    bool inFront = false;  // false once the aim has passed behind the tracked view plane
};

// Where the aim through the point (x, y) of the clean picture, fractions across
// and down, lands in the tracked one.
inline Point AimPoint(const float clean[12], const float tracked[12], float x, float y, float fovRadians, float ratio) {
    const float tanHalfV = std::tan(fovRadians * 0.5f);
    const float tanHalfH = tanHalfV * ratio;
    const std::optional<rendering::NdcPoint> ndc =
        rendering::ReprojectNdc({2 * x - 1, 1 - 2 * y}, {{}, BasisOf(clean), tanHalfH, tanHalfV},
                                {{}, BasisOf(tracked), tanHalfH, tanHalfV}, std::nullopt, kInFront);
    Point out;
    if (!ndc) return out;
    out.x = std::clamp(0.5f + static_cast<float>(ndc->x) * 0.5f, 0.0f, 1.0f);
    out.y = std::clamp(0.5f - static_cast<float>(ndc->y) * 0.5f, 0.0f, 1.0f);
    out.inFront = true;
    return out;
}

// The point that sits in front of `tracked` where `point` sits in front of
// `clean`: projected through the tracked view, it lands where `point` would in
// the clean one. `scale` is tan(fov / 2) of the tracked view over the clean
// one's, for a view drawn at a FOV of its own (GameFov): the point is moved out
// from the centre line by as much, so a wider picture still lands it where the
// game's own FOV would.
inline void IntoTrackedView(const float clean[12], const float tracked[12], const float point[3], float out[3],
                            float scale = 1.0f) {
    // Core's cameras read the other way round: the point is resolved in its drawn
    // camera and rebuilt in its clean one, the camera the game projects through.
    rendering::FrameCameras c;
    for (int i = 0; i < 3; ++i) {
        c.drawnRight[i] = clean[4 * i];
        c.drawnFwd[i] = clean[4 * i + 1];
        c.drawnUp[i] = clean[4 * i + 2];
        c.drawnEye[i] = clean[4 * i + 3];
        c.cleanRight[i] = tracked[4 * i];
        c.cleanFwd[i] = tracked[4 * i + 1];
        c.cleanUp[i] = tracked[4 * i + 2];
        c.cleanEye[i] = tracked[4 * i + 3];
    }
    rendering::ReprojectWorldPoint(c, point, scale, out);
}

// The point that, projected through `now`, the game's camera for the frame it
// is placing things in, lands where `point` will in that frame's drawn view.
// The drawn view is taken to sit off `now` as the last frame's drawn view
// `lastTracked` sat off its game camera `lastClean`, and to be drawn at
// `scale` times the tangent of the game's own FOV (GameFov).
inline void IntoDrawnView(const float now[12], const float lastClean[12], const float lastTracked[12], const float point[3],
                          float out[3], float scale = 1.0f) {
    float atLast[3];
    IntoTrackedView(now, lastClean, point, atLast);
    IntoTrackedView(lastTracked, now, atLast, out, 1.0f / scale);
}

}  // namespace uht::cry::aim
