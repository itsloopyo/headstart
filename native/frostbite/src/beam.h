// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include "fb_math.h"

// Telling the player's weapon light from the renderer's other lights, with no game in it.
//
// Dead Space aims the gun's flashlight at where the aim lands: in rig run r7 (2026-12-15) the beam started 1.4 m from the
// game's camera and met the camera's line of sight 4.8 m ahead, at the wall the gun was aimed at. The log says which
// light came nearest when none is taken. A transform comes as four rows of four floats, the fourth row its place in the
// world (discover.h LightSetter); the beam runs along a light's -Z but along its parent's +Z, so each axis either way is
// tried.
namespace uht::frostbite::beam {

// A light this far from the game's camera, or further, is not one the player carries.
inline constexpr double kNearM = 3.0;
// A beam taken up runs within this of the camera's line of sight and crosses it at least kCrossM ahead of the
// camera, passing it no further off than kCrossRatio of that distance (2 degrees as seen from the camera).
inline constexpr double kTakeDeg = 30.0;
inline constexpr double kCrossM = 0.5;
inline constexpr double kCrossRatio = 0.035;
// A beam already taken up is kept while it stays near and within this of the line of sight, wider than it is taken
// up by, so a fast turn of the camera that the beam follows a frame or two late does not let it go.
inline constexpr double kKeepDeg = 45.0;

struct Fit {
    int axis = -1;           // the row the beam runs along, 0 to 2
    bool negative = false;   // along the row's negative
    double degrees = 180;    // from the camera's line of sight
    double fromCameraM = 0;  // the light's place from the camera's
    double gapM = 0;         // the least distance between the beam and the line of sight, ahead of both
    double aheadM = 0;       // how far along the line of sight that is
};

// How the light whose transform is `rows` sits against `camera`'s line of sight, its beam taken to run along row
// `axis` (0 to 2), the negative way when `negative`. A row of no length fits nothing (axis -1).
inline Fit MeasureAlong(const float (*rows)[4], const nd::Camera& camera, int axis, bool negative) {
    const V3 at{rows[3][0], rows[3][1], rows[3][2]};
    const V3 f = camera.dir;
    Fit fit;
    fit.fromCameraM = nd::Length(at - camera.pos);
    const V3 row{rows[axis][0], rows[axis][1], rows[axis][2]};
    const double length = nd::Length(row);
    if (length < 1e-6) return fit;
    const V3 beam = row * ((negative ? -1.0 : 1.0) / length);
    fit.axis = axis;
    fit.negative = negative;
    fit.degrees = std::acos(std::clamp(nd::Dot(beam, f), -1.0, 1.0)) * nd::kDegPerRad;
    // The closest points of the rays at + s beam and camera + t f, s and t not below 0.
    const V3 w = at - camera.pos;
    const double cross = nd::Dot(beam, f), d = nd::Dot(beam, w), e = nd::Dot(f, w);
    const double denominator = 1.0 - cross * cross;
    double s = 0, t = e;
    if (denominator > 1e-9) {
        s = (cross * e - d) / denominator;
        t = (e - cross * d) / denominator;
    }
    if (s < 0) {
        s = 0;
        t = e;
    }
    if (t < 0) {
        t = 0;
        s = std::max(0.0, -d);
    }
    fit.gapM = nd::Length((at + beam * s) - (camera.pos + f * t));
    fit.aheadM = t;
    return fit;
}

// How the light whose transform is `rows` sits against `camera`'s line of sight, its beam taken to run along whichever
// of its axes, either way, is nearest that line.
inline Fit Measure(const float (*rows)[4], const nd::Camera& camera) {
    Fit best = MeasureAlong(rows, camera, 0, false);
    for (int axis = 0; axis < 3; ++axis)
        for (const bool negative : {false, true}) {
            const Fit f = MeasureAlong(rows, camera, axis, negative);
            if (f.axis >= 0 && (best.axis < 0 || f.degrees < best.degrees)) best = f;
        }
    return best;
}

// Whether a light not yet taken up is the weapon's.
inline bool Takes(const Fit& f) {
    return f.axis >= 0 && f.fromCameraM < kNearM && f.degrees <= kTakeDeg && f.aheadM >= kCrossM && f.gapM <= kCrossRatio * f.aheadM;
}

// Whether a light taken up still is, measured along the axis it was taken up by (MeasureAlong).
inline bool Keeps(const Fit& f) { return f.axis >= 0 && f.fromCameraM < kNearM && f.degrees <= kKeepDeg; }

// The same for a light set just now. One the game has not set every frame, as through a slow frame, may be another light
// given its handle, so it has to point where the aim does again.
inline bool StillHeld(const Fit& f, bool everyFrame) { return everyFrame ? Keeps(f) : Takes(f); }

}  // namespace uht::frostbite::beam
