// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>

#include "frame.h"
#include "game.h"
#include "view_hook.h"
#include "view_types.h"

// The game's crosshair, drawn where the clean aim lands in the tracked view
// (profile.h Reticle).
namespace uht::exported::reticle {

struct Offset {
    double x = 0, y = 0;  // pixels from the middle of the screen, x right, y down
};

// Where `point` lands in a view from `location` along `rotation`, as pixels
// from the middle of a `width` by `height` screen drawn at `fovDeg` across its
// height (`verticalFov`) or its width. Nothing when the point is level with
// the eye or behind it.
inline std::optional<Offset> Project(const Vec3& point, const Vec3& location, const Rot& rotation, double fovDeg, bool verticalFov,
                                     double width, double height) {
    namespace rendering = ::cameraunlock::rendering;
    const double half = std::tan(fovDeg * ::cameraunlock::math::kPi / 360.0);
    const double halfWidth = verticalFov ? half * width / height : half;
    const double halfHeight = verticalFov ? half : half * height / width;
    const std::optional<rendering::NdcPoint> ndc = rendering::ProjectPointToNdc(
        {point.x, point.y, point.z}, {location.x, location.y, location.z},
        ::cameraunlock::unreal::FRotator{rotation.pitch, rotation.yaw, rotation.roll}, halfWidth, halfHeight, {0, 0});
    if (!ndc) return std::nullopt;
    return Offset{0.5 * width * ndc->x, -0.5 * height * ndc->y};
}

// The window pixel, from the top left, that `at` names on a `width` by
// `height` screen.
inline Offset WindowPixel(const Offset& at, double width, double height) { return {0.5 * width + at.x, 0.5 * height + at.y}; }

// Which way a larger place moves an element along one axis, from where its
// corner was before a nudge up the axis and after it: 1, -1, or 0 when it did
// not move.
inline float NudgeSign(float before, float after) { return after > before ? 1.0f : after < before ? -1.0f : 0.0f; }

// A move of `pixels` from the screen's middle in the units of an element's
// parent, on a window `windowPixels` across that the UI's screen spans in
// `screenUnits`, where one parent unit moves the element `perParentUnit`
// screen units (negative where a larger place moves it back).
inline double ParentUnits(double pixels, double windowPixels, double screenUnits, double perParentUnit) {
    return pixels * screenUnits / windowPixels / perParentUnit;
}

// How many vertices an unlock of `count` of `stride` bytes may move, when a
// lock handed out `lockedCount` of `lockedStride`: none when the strides
// differ, never more than the lock gave.
inline std::uint32_t MovableVertices(std::uint32_t lockedCount, std::uint32_t lockedStride, std::uint32_t count, std::uint32_t stride) {
    if (stride != lockedStride || stride < 8) return 0;
    return count < lockedCount ? count : lockedCount;
}

// The change of place that moves an element by (`x`, `y`) on the UI's screen,
// where a unit of place along x moves it (m[0], m[1]) there and a unit along
// y moves it (m[2], m[3]); nothing when the two moves are within a thousandth
// of a radian of one line, or either is no move.
inline std::optional<Offset> PlaceFor(const float m[4], double x, double y) {
    const double det = static_cast<double>(m[0]) * m[3] - static_cast<double>(m[2]) * m[1];
    if (!(std::fabs(det) > 1e-3 * std::hypot(m[0], m[1]) * std::hypot(m[2], m[3]))) return std::nullopt;
    return Offset{(m[3] * x - m[2] * y) / det, (m[0] * y - m[1] * x) / det};
}

// How an element moves on the UI's screen: `m` per unit of place, as PlaceFor
// takes it, `at` where it reads once its place `base` is set, and `jump` how
// far that is from where it read before.
struct Nudge {
    float m[4] = {};
    Offset at, jump;
};

// Nudges an element's place by `step` along x and then y from `base`, reading
// its place on the UI's screen with `get` and setting its place with `set`
// (each false when its call fails), and sets `base` back last. Each nudge is
// measured from where setting `base` puts the element, not from where it read
// before: an element can read elsewhere until its place is first set, and that
// difference taken into both nudges turns the measure. Nothing when a call
// fails.
template <class V, class Set, class Get>
std::optional<Nudge> MeasureNudge(const V& base, float step, Set&& set, Get&& get) {
    V before, settled, alongX = base, alongY = base, movedX, movedY;
    alongX.v[0] += step;
    alongY.v[1] += step;
    const bool read = get(before) && set(base) && get(settled) && set(alongX) && get(movedX) && set(alongY) && get(movedY);
    if (!set(base) || !read) return std::nullopt;
    Nudge n;
    n.m[0] = (movedX.v[0] - settled.v[0]) / step;
    n.m[1] = (movedX.v[1] - settled.v[1]) / step;
    n.m[2] = (movedY.v[0] - settled.v[0]) / step;
    n.m[3] = (movedY.v[1] - settled.v[1]) / step;
    n.at = {settled.v[0], settled.v[1]};
    n.jump = {static_cast<double>(settled.v[0]) - before.v[0], static_cast<double>(settled.v[1]) - before.v[1]};
    return n;
}

// The elements with nothing below them, below `element`, however deep, into
// `out`; how many, or -1 when a call fails, an element is missing or there
// are more than `capacity`. Uses the reticle's child_count and child.
int Leaves(const BoundReticle& reticle, std::uintptr_t element, std::uintptr_t* out, int capacity);

// Holds the head pose while the crosshair cannot be placed, and lets it go once it
// can (aim_hold.h); on every view frame, so a failed element that is no longer
// drawn stops holding it.
void Report();
// Hooks the reticle from hook slot `firstSlot` on: the draw and the point
// call, or each of an element's hooks; the next free slot. A GUI element by
// path takes none.
int Install(const BoundReticle& reticle, const frame::Map& map, int firstSlot);

// A GUI element by path, placed on the [view] hook's thread after its call:
// `drawn` the view it drew, nothing when it drew the clean one. With `cast`
// the aim was cast along the clean view, and `hit` is where it hits, nothing
// when it hits nothing; without, the aim lands at the reticle's distance.
void PlaceGui(const Runtime& rt, const std::optional<view::Drawn>& drawn, bool cast, const std::optional<Vec3>& hit);

}  // namespace uht::exported::reticle
