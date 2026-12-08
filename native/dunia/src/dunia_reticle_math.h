// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>

#include "dunia_frame.h"

// Where the shot lands on the picture the head pose draws. The game keeps its
// crosshair as x right and y down, 1 at the frame's edge, from its own camera,
// where the shot's line is the middle; drawn from the tracked camera, that
// line meets the picture somewhere else.
namespace uht::dunia::reticle {

struct View {
    frame::V3 eye, forward, up;  // metres, unit forward and up
};

// The point `distance` metres down the clean view's forward, as x right and y
// down on the drawn view's picture, with `tanHalf` the tangent of half the
// horizontal field of view and `aspect` the picture's width over height.
// A point beside or behind the drawn eye is off the picture: it is put on the
// frame's edge on its side, so the crosshair points the way the shot went.
// Nothing for a point straight behind, or a view that cannot be drawn.
inline std::optional<std::array<float, 2>> AimOnDrawn(const View& clean, const View& drawn, double distance, double tanHalf,
                                                      double aspect) {
    if (!(tanHalf > 0) || !(aspect > 0) || !(distance > 0)) return std::nullopt;
    const double px = clean.eye.x + double(clean.forward.x) * distance - drawn.eye.x;
    const double py = clean.eye.y + double(clean.forward.y) * distance - drawn.eye.y;
    const double pz = clean.eye.z + double(clean.forward.z) * distance - drawn.eye.z;
    const frame::V3& f = drawn.forward;
    const frame::V3& u = drawn.up;
    // Dunia's world is right-handed with X right, Y forward and Z up, so right
    // is forward x up.
    const double rx = double(f.y) * u.z - double(f.z) * u.y;
    const double ry = double(f.z) * u.x - double(f.x) * u.z;
    const double rz = double(f.x) * u.y - double(f.y) * u.x;
    namespace rendering = ::cameraunlock::rendering;
    const rendering::ViewBasis basis{{f.x, f.y, f.z}, {rx, ry, rz}, {u.x, u.y, u.z}};
    const double tanY = tanHalf / aspect;
    // A point nearly straight behind has no side worth pointing to.
    const rendering::EdgePinRule rule{{0.05, 0}, rendering::EdgeDirection::Ndc, false, 1e-6 * distance / tanHalf};
    const std::optional<rendering::NdcPoint> ndc = rendering::ProjectOffsetToNdcEdgePinned({px, py, pz}, basis, tanHalf, tanY, rule);
    if (!ndc) return std::nullopt;
    return std::array<float, 2>{static_cast<float>(ndc->x), static_cast<float>(-ndc->y)};
}

// The perspective projections found in a render camera, and the tangent of
// half the horizontal field of view they were drawn with when they agree.
struct Projection {
    int found = 0;
    std::optional<double> tanHalf;  // set when found > 0 and all agree
};

// Read off the perspective projection the builder left in a render camera:
// every 4x4, starting at any float of the first `floats`, with x and y scales
// positive, the rest of its first two rows zero, no w in its last diagonal, a
// 1 (or -1) carrying depth into w, and y's scale over x's the picture's width
// over height. An orthographic one (a 1 in its last diagonal) and an inverse
// (the scales' ratio upside down) are passed over. Two that say different
// angles say none: which is drawn is not known. The source camera's own field
// does not say it: Far Cry 2 keeps the perspective angle apart from the field
// its orthographic size uses, and how the angle is read (horizontal, or
// vertical at 4:3 or 16:9) is a game setting.
inline Projection ProjectionTanHalf(const float* m, std::size_t floats, double aspect) {
    Projection out;
    if (!m || !(aspect > 0)) return out;
    double first = 0;
    bool agree = true;
    for (std::size_t at = 0; at + 16 <= floats; ++at) {
        const float* p = m + at;
        if (!(p[0] > 0) || !(p[5] > 0) || !std::isfinite(p[0]) || !std::isfinite(p[5])) continue;
        if (p[1] != 0 || p[2] != 0 || p[3] != 0 || p[4] != 0 || p[6] != 0 || p[7] != 0 || p[15] != 0) continue;
        if (!(std::fabs(std::fabs(p[11]) - 1) < 1e-4 || std::fabs(std::fabs(p[14]) - 1) < 1e-4)) continue;
        if (!(std::fabs(double(p[5]) / p[0] / aspect - 1) < 0.02)) continue;
        const double t = 1.0 / p[0];
        if (out.found++ == 0) first = t;
        else if (std::fabs(t / first - 1) > 1e-4) agree = false;
    }
    if (out.found > 0 && agree) out.tanHalf = first;
    return out;
}

// The view turned to look through the point (x right, y down, 1 at the
// frame's edge) of its own picture, eye and up as they were: what a script
// that puts the crosshair off the middle (a turret's) aims along. Nothing for
// a view that cannot be drawn.
inline std::optional<View> Through(const View& v, double x, double y, double tanHalf, double aspect) {
    if (!(tanHalf > 0) || !(aspect > 0) || !std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
    const frame::V3& f = v.forward;
    const frame::V3& u = v.up;
    const double rx = double(f.y) * u.z - double(f.z) * u.y;
    const double ry = double(f.z) * u.x - double(f.x) * u.z;
    const double rz = double(f.x) * u.y - double(f.y) * u.x;
    namespace rendering = ::cameraunlock::rendering;
    const ::cameraunlock::unreal::FVector d =
        rendering::UnprojectNdc({x, -y}, {{f.x, f.y, f.z}, {rx, ry, rz}, {u.x, u.y, u.z}}, tanHalf, tanHalf / aspect);
    const double n = std::sqrt(d.X * d.X + d.Y * d.Y + d.Z * d.Z);
    if (!(n > 0) || !std::isfinite(n)) return std::nullopt;
    View out = v;
    out.forward = {static_cast<float>(d.X / n), static_cast<float>(d.Y / n), static_cast<float>(d.Z / n)};
    return out;
}

}  // namespace uht::dunia::reticle
