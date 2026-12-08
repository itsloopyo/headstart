// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/rendering/hud_frame.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "hud_shape.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of a Naughty Dog render camera, with no game in it.
//
// The render camera keeps its world axes as three rows, left, up and the
// direction it looks, then its position, each four floats (discover.h). The
// world is in metres, Y up and right-handed: left x up = direction. The shared
// frame (view_types.h) is in centimetres with forward x right = up, the other
// hand, so the world goes into it through a mirror: shared (forward, right,
// up) = (z, -x, y).
namespace uht::nd {

namespace cu = ::cameraunlock::unreal;

inline constexpr double kDegPerRad = 180.0 / 3.14159265358979323846;

using namespace ::uht::vec;


// The render camera's axes and position in the world.
struct Camera {
    V3 left, up, dir, pos;
};

inline cu::FVector ToSharedDir(const V3& v) { return {v.z, -v.x, v.y}; }
inline V3 FromSharedDir(const cu::FVector& v) { return {-v.Y, v.Z, v.X}; }

// The camera in the shared frame: forward is its direction, right the
// opposite of its left.
inline void ToShared(const Camera& c, Vec3& location, Rot& rotation) {
    const cu::FRotator r = cu::QuatToRotator(cu::QuatFromAxes(ToSharedDir(c.dir), ToSharedDir(-c.left), ToSharedDir(c.up)));
    rotation = {r.Pitch, r.Yaw, r.Roll};
    const cu::FVector e = ToSharedDir(c.pos * kCmPerMetre);
    location = {e.X, e.Y, e.Z};
}

inline Camera FromShared(const Vec3& location, const Rot& rotation) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    Camera c;
    c.dir = FromSharedDir(cu::QuatRotateVec(q, {1, 0, 0}));
    c.left = -FromSharedDir(cu::QuatRotateVec(q, {0, 1, 0}));
    c.up = FromSharedDir(cu::QuatRotateVec(q, {0, 0, 1}));
    c.pos = FromSharedDir({location.x, location.y, location.z}) * (1.0 / kCmPerMetre);
    return c;
}

// The FOV across, in degrees, of a projection whose first diagonal entry is
// `m00`, 1 / tan(fov / 2) in size. The engine's is negative, as its x axis
// points left (seen in game, 2026-11-11: -1.428 beside m11 2.539 at 16:9).
// 0 for an entry of 0.
inline double HorizontalFovDeg(double m00) { return m00 != 0 ? 2.0 * std::atan(1.0 / std::fabs(m00)) * kDegPerRad : 0; }

// The point `distance` metres down the ray through (x, y) of the `clean` view, in the `drawn` one: x and y run -1
// to 1, x by the projection's sign (the engine's to the right with its m00 negative) and y up. An infinite distance
// is the ray's direction, which no lean moves. False, with x and y as they were, when the point is not in front of
// the drawn view, or so near its side that it would be thrown off the screen.
inline bool Reproject(const Camera& clean, const Camera& drawn, double m00, double m11, double distance, double& x, double& y) {
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](const V3& v) { return cu::FVector{v.x, v.y, v.z}; };
    // The camera's x axis is its left; a negative m00 turns screen x to its right, so the basis's right is left times m00's sign.
    const auto frame = [&](const Camera& c) {
        return rendering::ViewFrame{vec(c.pos), {vec(c.dir), vec(c.left * std::copysign(1.0, m00)), vec(c.up * std::copysign(1.0, m11))},
                                    1.0 / std::fabs(m00), 1.0 / std::fabs(m11)};
    };
    const std::optional<rendering::NdcPoint> p = rendering::ReprojectNdc({x, y}, frame(clean), frame(drawn), distance, {0, 1e-3});
    if (!p) return false;
    x = p->x;
    y = p->y;
    return true;
}

// The angle, in degrees, whose cosine is `c`, taken as 1 or -1 past them.
inline double DegreesFromCos(double c) { return std::acos(std::fmax(-1.0, std::fmin(1.0, c))) * kDegPerRad; }

// The drawn picture's width over its height, from its projection's first two diagonal entries; 0 for none.
inline double PictureShape(double m00, double m11) { return m00 != 0 ? std::fabs(m11 / m00) : 0; }

// Why the HUD's canvas, `width` by `height`, cannot be laid over the screen, or empty when it can. The game takes
// the reticle's place onto its canvas and, for the shot, onto the screen by two functions of its own
// (discover_render.cpp ReadCanvas and ReadScreenPlace), but what the second divides by is not recorded, and the
// reticle was only seen moved at 16:9: how the canvas is scaled onto a screen of another shape is not known. So it
// is laid on only while it, the picture (PictureShape) and the window are one shape (hud_shape.h).
inline std::string CanvasUnsettled(double width, double height, double pictureShape, double screenWidth, double screenHeight) {
    return ::uht::hud::UnknownScalingUnsettled(width, height, pictureShape, screenWidth, screenHeight);
}

// The point (x, y) on the HUD's canvas, `width` by `height` with y down, that the shot is aimed through in the
// `clean` view, moved to where the point `distance` metres down it is seen in the `drawn` one (Reproject). For a
// canvas CanvasUnsettled accepts, one shape with the picture, which fills it. False, with `p` as it was, where
// Reproject is.
inline bool ReprojectOnCanvas(const Camera& clean, const Camera& drawn, double m00, double m11, double distance, double width, double height,
                              float* p) {
    namespace rendering = ::cameraunlock::rendering;
    const rendering::HudSpace canvas{width, height, 0, 0, false, rendering::HudScaleMode::Stretch};
    const rendering::DrawnPicture picture = rendering::FullPicture(width, height);
    const rendering::NdcPoint from = rendering::HudToNdc({p[0], p[1]}, picture, canvas);
    double x = from.x, y = from.y;
    if (!Reproject(clean, drawn, m00, m11, distance, x, y)) return false;
    const rendering::HudPoint at = rendering::NdcToHud({x, y}, picture, canvas);
    p[0] = static_cast<float>(at.x);
    p[1] = static_cast<float>(at.y);
    return true;
}

// The first-person eye: the head `joint` moved by `offset`, right, up and ahead along the `clean` camera's level
// heading (its left crossed with the world's up, which is Y).
inline V3 EyeAt(const V3& joint, const Camera& clean, const std::array<double, 3>& offset) {
    const V3 up{0, 1, 0};
    V3 ahead = Cross(clean.left, up);
    ahead = ahead * (1.0 / Length(ahead));
    const V3 right = Cross(ahead, up);
    return joint + right * offset[0] + up * offset[1] + ahead * offset[2];
}

// The level heading of a view looking along `dir`, as the four floats the engine keeps a direction in: `dir` with its
// height dropped, one long. False, with `out` as it was, for a view looking so nearly straight up or down that it
// has no heading to speak of.
inline bool LevelHeading(const V3& dir, float out[4]) {
    const V3 level{dir.x, 0, dir.z};
    const double length = Length(level);
    if (length < 0.05) return false;
    out[0] = static_cast<float>(level.x / length);
    out[1] = 0;
    out[2] = static_cast<float>(level.z / length);
    out[3] = 0;
    return true;
}

// How far the eye at `from` may go along the unit `along` before it is `standoff` from the surface a sphere swept
// the same way touched at `contact`, its centre then at `centre`: the surface is taken as the plane through the
// contact facing the centre, so a wall met at a slant holds the eye standoff / cos(slant) along the lean, not the
// standoff. Infinity when the lean does not close on that plane; 0 when the centre is on the contact and the plane
// cannot be told; negative when the eye is already nearer than the standoff.
inline double LeanRoom(const V3& from, const V3& along, const V3& centre, const V3& contact, double standoff) {
    const V3 off = centre - contact;
    const double gap = Length(off);
    if (gap < 1e-4) return 0;
    const V3 facing = off * (1.0 / gap);
    const double closing = -Dot(along, facing);
    if (closing <= 1e-3) return std::numeric_limits<double>::infinity();
    return (Dot(from - contact, facing) - standoff) / closing;
}

// `v` turned by the head's turn from the `clean` view to the `drawn` one, scaled by `multiplier` (core's CarryTurn).
inline V3 TurnedWithHead(const Camera& clean, const Camera& drawn, const V3& v, double multiplier) {
    const auto rows = [](const Camera& c, float (*out)[4]) {
        const V3 axes[3] = {c.left, c.up, c.dir};
        for (int i = 0; i < 3; ++i) {
            out[i][0] = static_cast<float>(axes[i].x);
            out[i][1] = static_cast<float>(axes[i].y);
            out[i][2] = static_cast<float>(axes[i].z);
            out[i][3] = 0;
        }
    };
    float c[3][4], d[3][4];
    rows(clean, c);
    rows(drawn, d);
    float carried[3][4] = {{static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z), 0}, {}, {}};
    ::cameraunlock::effects::CarryTurn(carried, c, d, multiplier);
    return {carried[0][0], carried[0][1], carried[0][2]};
}

}  // namespace uht::nd
