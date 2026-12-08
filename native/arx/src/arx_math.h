// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of Arx Fatalis's camera, with no game in it.
//
// The world is measured in centimetres (the player's eye sits 170 units over
// his feet) with x and z level and y pointing down. A camera has a pitch `a`
// (positive looks down) and a yaw `b` (growing turns the view left), in
// degrees, and the renderer's main projection, which every level polygon and
// object goes through, projects a point by moving it by the eye, turning it by
// the yaw about y and then by the pitch about x, in that order, and dividing
// the turned x and y by the turned depth before scaling them and adding the
// screen's centre (OnScreen below), so the view's forward is
// (-sin b cos a, sin a, cos b cos a). Its roll is not in that projection at
// all; the backend turns what it puts on the screen instead (ScreenRoll). arx-fatalis-headtracking's notes, "Coordinate
// conventions", checked in a running game there with the screen moving as
// these say.
//
// The shared frame (view_types.h) has x forward, y right, z up; a world point
// goes into it as (z, x, -y), so at yaw 0 the view's forward, right and down
// land on the shared forward, right and down.
namespace uht::arx {

constexpr double kDeg = kPi / 180.0;

using namespace ::uht::vec;

// A camera's pitch and yaw, as the engine keeps them: degrees wrapped into
// [0, 360), a look up being 301..360.
struct Angles {
    double a = 0, b = 0;
};

inline double Wrap360(double deg) {
    double w = std::fmod(deg, 360.0);
    if (w < 0) w += 360.0;
    return w;
}

// -180..180.
inline double Unwrap(double deg) {
    const double w = Wrap360(deg);
    return w > 180.0 ? w - 360.0 : w;
}

inline V3 Forward(const Angles& g) {
    const double a = g.a * kDeg, b = g.b * kDeg;
    return {-std::sin(b) * std::cos(a), std::sin(a), std::cos(b) * std::cos(a)};
}

inline Vec3 ToSharedPoint(const V3& p) { return {p.z, p.x, -p.y}; }
inline V3 FromSharedPoint(const Vec3& p) { return {p.y, -p.z, p.x}; }
inline V3 FromSharedDir(const Vec3& d) { return FromSharedPoint(d); }

// The view's turn in the shared frame: a look down is a negative pitch, and a
// yaw that turns the view left is a negative yaw. The camera's own roll is
// taken as none: the projections most of the world goes through draw none.
inline Rot ToSharedRotation(const Angles& g) { return {-Unwrap(g.a), -Unwrap(g.b), 0.0}; }

// A roll of the view, in the engine's sense: a positive roll is the head
// tilted right (arx-fatalis-headtracking's notes, "Coordinate
// conventions", angle.g), as a positive roll is in the shared frame. It turns
// a point in the view's x and y (y down) the way the engine's roll-aware
// projections do, so the picture turns anticlockwise on the screen. The
// projection scales x and y alike, so a screen point turned about the
// screen's centre is the projection of the turned view point.
struct ScreenRoll {
    double c = 1, s = 0;

    explicit ScreenRoll(double deg = 0) : c(std::cos(deg * kDeg)), s(std::sin(deg * kDeg)) {}

    template <class T>
    void Turn(T& x, T& y) const {
        const T nx = static_cast<T>(c * x + s * y);
        y = static_cast<T>(c * y - s * x);
        x = nx;
    }

    template <class T>
    void TurnAbout(T& x, T& y, double cx, double cy) const {
        double dx = x - cx, dy = y - cy;
        Turn(dx, dy);
        x = static_cast<T>(dx + cx);
        y = static_cast<T>(dy + cy);
    }

    // The same turn on a Direct3D view matrix (row vectors, a point's view x
    // and y in columns 0 and 1, y up), so the frustum built from it bounds
    // the turned picture.
    void TurnView(float* m) const {
        for (int row = 0; row < 4; ++row) {
            float x = m[row * 4], down = -m[row * 4 + 1];
            Turn(x, down);
            m[row * 4] = x;
            m[row * 4 + 1] = -down;
        }
    }
};

// The pitch band the game keeps the player's own look inside: it pushes the
// desired pitch back out of (74.9, 301) on every mouse frame, so it never
// draws past 74.9 degrees down or 59 up. Past 90 the projection's cos(a)
// changes sign and the world behind is drawn in front, so the head's pitch is
// kept inside that band too, unless the game's own pitch is already outside it
// (a script can set it). arx-fatalis-headtracking src/engine_boundary.h:31-74.
constexpr double kPitchDown = 74.9;
constexpr double kPitchUp = -59.0;

// The clean angles turned by what the pose did to the shared rotation, the
// pitch kept inside the game's band.
inline Angles Turned(const Angles& clean, const Rot& cleanShared, const Rot& drawn) {
    const double cleanPitch = Unwrap(clean.a);
    const double lo = cleanPitch < kPitchUp ? cleanPitch : kPitchUp;
    const double hi = cleanPitch > kPitchDown ? cleanPitch : kPitchDown;
    double pitch = cleanPitch - Unwrap(drawn.pitch - cleanShared.pitch);
    pitch = pitch > hi ? hi : (pitch < lo ? lo : pitch);
    return {Wrap360(pitch), Wrap360(clean.b - Unwrap(drawn.yaw - cleanShared.yaw))};
}

// The vertical FOV, in degrees, the engine draws a camera's focal at: the
// piecewise map from focal to field of view the engine hands its projection.
// Constants read out of arx.exe in arx-fatalis-headtracking's notes,
// "The focal map in the mod was wrong above focal 700".
inline double FovYDeg(double focal) {
    if (focal < 200) return 168.5 - 0.34 * focal;
    if (focal < 300) return 150.5 - 0.25 * focal;
    if (focal < 400) return 124.0 - 0.155 * focal;
    if (focal < 500) return 106.0 - 0.11 * focal;
    if (focal < 600) return 88.5 - 0.075 * focal;
    if (focal < 700) return 76.5 - 0.055 * focal;
    if (focal < 800) return 69.5 - 0.045 * focal;
    return 33.5;
}

// The renderer's pixels per unit of x1/z1: half the screen's height over
// tan(fov / 2), on both axes (the engine's projection matrix build scales its
// x term by the height over the width and then by half the width).
inline double ProjectionScale(double focal, double halfHeight) { return halfHeight / std::tan(FovYDeg(focal) * 0.5 * kDeg); }

// Where a world point shows on a screen drawn from `eye` at `g`, in pixels;
// `atInfinity` takes `point` as a direction instead. False when it is behind
// the view or within a hair of its plane.
inline bool OnScreen(const V3& point, bool atInfinity, const V3& eye, const Angles& g, double scale, double cx, double cy, double& x,
                     double& y) {
    const V3 v = atInfinity ? point : point - eye;
    const double a = g.a * kDeg, b = g.b * kDeg;
    const double x1 = v.z * std::sin(b) + v.x * std::cos(b);
    const double t = v.z * std::cos(b) - v.x * std::sin(b);
    const double z1 = v.y * std::sin(a) + t * std::cos(a);
    const double y1 = v.y * std::cos(a) - t * std::sin(a);
    if (!(z1 > 0.01 * Length(v))) return false;
    x = x1 * scale / z1 + cx;
    y = y1 * scale / z1 + cy;
    return true;
}

}  // namespace uht::arx
