// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/rendering/weapon_pass_axes.h>
#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where the 4A camera meets the shared view frame (view_types.h). 4A publishes
// one camera per frame as a block its view builder is handed with pointers to
// the position (metres), forward and up rows, each a float4 (block_view.cpp,
// BuilderFn); the projection's m11, 1/tan(vfov/2), sits where the builder loads
// it from (discovery.h, DiscoverProjectionM11).
//
// The world is left-handed with +Y up and right == cross(up, forward), so a 4A
// vector (x right, y up, z forward) is the shared (X forward, Y right, Z up)
// vector (z, x, y): a rotation, not a mirror.
namespace uht::four_a {

// Where an entity keeps the float rows of its world transform (right, up,
// forward, position), from the pointer its holder keeps: +0x30 in the Enhanced
// Edition, which the engine's matrix narrowing writes (a write watch in play,
// metro-exodus-enhanced-edition-headtracking's notes, "The float basis is a
// COPY"), and +0x20 in the original Metro Exodus (1.0.0.7), which its transform
// row writer writes (discovery.h, DiscoverRowWriters). Both routines are handed
// the rows as a pointer their callers pass down, and the caller that passes the
// torch's was only ever seen in play, so these were measured there; a build
// that moves the rows leaves the follow logging that nothing writes them.
constexpr std::size_t kEntityTransform = 0x30;
constexpr std::size_t kWrittenTransform = 0x20;

struct Camera {
    float position[4];
    float forward[4];
    float up[4];
    float right[4];
};

struct SharedView {
    Vec3 location;
    Rot rotation;
};

namespace detail {

namespace cu = ::cameraunlock::unreal;

inline cu::FVector Across(const float* v) { return {v[2], v[0], v[1]}; }

inline void Back(const cu::FVector& v, double scale, float* out) {
    out[0] = static_cast<float>(v.Y * scale);
    out[1] = static_cast<float>(v.Z * scale);
    out[2] = static_cast<float>(v.X * scale);
}

inline double Dot(const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

inline cu::FVector Normal(const cu::FVector& v) {
    const double n = std::sqrt(Dot(v, v));
    return {v.X / n, v.Y / n, v.Z / n};
}

constexpr double kRadToDeg = 57.29577951308232;

}  // namespace detail

// The camera the view builder is handed, with the right axis that goes with
// it, cross(up, forward), as one of the builder's callers writes it beside the
// rows it hands over (both Steam builds).
inline Camera Handed(const float* position, const float* forward, const float* up) {
    Camera c{};
    for (int i = 0; i < 3; ++i) c.position[i] = position[i], c.forward[i] = forward[i], c.up[i] = up[i];
    c.right[0] = up[1] * forward[2] - up[2] * forward[1];
    c.right[1] = up[2] * forward[0] - up[0] * forward[2];
    c.right[2] = up[0] * forward[1] - up[1] * forward[0];
    return c;
}

// Whether the camera is one the view could be built from: a finite position
// and finite unit forward and up at right angles. A block mid-write, or one not
// yet built, fails it and is left alone.
inline bool IsCameraBasis(const Camera& c) {
    const float* axes[2] = {c.forward, c.up};
    for (const float* a : axes) {
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(a[i])) return false;
        const double len = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
        if (std::fabs(len - 1.0) > 1e-3) return false;
    }
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(c.position[i])) return false;
    return std::fabs(double(c.forward[0]) * c.up[0] + double(c.forward[1]) * c.up[1] + double(c.forward[2]) * c.up[2]) <= 1e-3;
}

inline SharedView ToShared(const Camera& c) {
    namespace cu = ::cameraunlock::unreal;
    using namespace detail;
    const cu::FVector f = Normal(Across(c.forward));
    const cu::FVector up = Normal(Across(c.up));
    const double yaw = std::atan2(f.Y, f.X) * kRadToDeg;
    const double pitch = std::atan2(f.Z, std::sqrt(f.X * f.X + f.Y * f.Y)) * kRadToDeg;
    const cu::FQuat4d level = cu::QuatFromEulerDeg(pitch, yaw, 0);
    const cu::FVector right0 = cu::QuatRotateVec(level, {0, 1, 0});
    const cu::FVector up0 = cu::QuatRotateVec(level, {0, 0, 1});
    // How far the up axis has turned from the unrolled up, about the view.
    const double roll = std::atan2(Dot(up, right0), Dot(up, up0)) * kRadToDeg;
    const cu::FVector at = Across(c.position);
    return {{at.X * 100.0, at.Y * 100.0, at.Z * 100.0}, {pitch, yaw, roll}};
}

// `clean` with its position and basis replaced by the posed view's; anything
// else in the rows (each position's and axis's fourth float) is kept.
inline Camera ToEngine(const SharedView& v, const Camera& clean) {
    namespace cu = ::cameraunlock::unreal;
    using namespace detail;
    Camera out = clean;
    const cu::FQuat4d q = cu::QuatFromEulerDeg(v.rotation.pitch, v.rotation.yaw, v.rotation.roll);
    Back(cu::QuatRotateVec(q, {1, 0, 0}), 1.0, out.forward);
    Back(cu::QuatRotateVec(q, {0, 0, 1}), 1.0, out.up);
    Back(cu::QuatRotateVec(q, {0, 1, 0}), 1.0, out.right);
    Back({v.location.x, v.location.y, v.location.z}, 0.01, out.position);
    return out;
}

// What the engine derived from the drawn camera (a point placed by it, a
// direction turned with it, its effects included) carried onto the clean
// camera: it keeps its place relative to the drawn camera's position and
// axes, now relative to the clean camera's. `position` may be null.
inline void OntoClean(const Camera& drawn, const Camera& clean, float* position, float* direction) {
    const float* const axes[2][3] = {{drawn.right, drawn.up, drawn.forward}, {clean.right, clean.up, clean.forward}};
    float from[3][4] = {}, to[3][4] = {}, rows[3][4] = {};
    for (int a = 0; a < 3; ++a)
        for (int i = 0; i < 3; ++i) from[a][i] = axes[0][a][i], to[a][i] = axes[1][a][i];
    for (int i = 0; i < 3; ++i) rows[0][i] = direction[i], rows[1][i] = position ? position[i] - drawn.position[i] : 0.0f;
    ::cameraunlock::effects::CarryTurn(rows, from, to, 1.0);
    for (int i = 0; i < 3; ++i) {
        direction[i] = rows[0][i];
        if (position) position[i] = clean.position[i] + rows[1][i];
    }
}

// A view-projection the engine built off the drawn camera (row vectors times
// view times projection), its effects included, made the one the clean camera
// would have given: a point is first moved as the clean camera is moved onto
// the drawn one.
inline void ViewProjectionOntoClean(const Camera& drawn, const Camera& clean, float (&viewProjection)[16]) {
    const float* const from[3] = {clean.right, clean.up, clean.forward};
    const float* const to[3] = {drawn.right, drawn.up, drawn.forward};
    double move[4][4] = {};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int a = 0; a < 3; ++a) move[i][j] += double(from[a][i]) * to[a][j];
    for (int j = 0; j < 3; ++j) {
        move[3][j] = drawn.position[j];
        for (int i = 0; i < 3; ++i) move[3][j] -= double(clean.position[i]) * move[i][j];
    }
    move[3][3] = 1;
    float out[16];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double sum = 0;
            for (int k = 0; k < 4; ++k) sum += move[r][k] * viewProjection[4 * k + c];
            out[4 * r + c] = static_cast<float>(sum);
        }
    for (int i = 0; i < 16; ++i) viewProjection[i] = out[i];
}

// The hud manager's record of the camera (discovery.h, HudSway: a lagged
// forward, the last forward and the last position, three floats each), kept
// relative to camera `from`, put in the same place relative to `to`.
inline void CarryHudRecord(const Camera& from, const Camera& to, float (&record)[9]) {
    float unused[3] = {0, 0, 1};
    OntoClean(from, to, nullptr, record);
    OntoClean(from, to, nullptr, record + 3);
    OntoClean(from, to, record + 6, unused);
}

// One over how far from the clean eye the game's look ray met the world, 0 when
// it met nothing or `point` is not on this camera's aim (a point left from
// before a cut or a turn). The aim is a cone with a rounded start, since a point
// at the face is off to the side after a small step.
inline double AimReciprocal(const Camera& clean, const float* point) {
    constexpr double kNearest = 0.25, kFurthest = 1e4, kAround = 0.3, kSpread = 0.577;  // tan 30 degrees
    double along = 0, square = 0;
    for (int i = 0; i < 3; ++i) {
        const double d = double(point[i]) - clean.position[i];
        along += d * clean.forward[i], square += d * d;
    }
    const double distance = std::sqrt(square);
    if (!(distance < kFurthest)) return 0;
    const double ahead = along > 0 ? along : 0;
    const double off = std::sqrt(std::fmax(0.0, square - ahead * ahead));
    if (off > kAround + kSpread * ahead) return 0;
    return 1.0 / (distance > kNearest ? distance : kNearest);
}

// The reciprocal eased over a tenth of a second or so, so an edge crossing the
// aim during a lean slides the crosshair and the gun instead of snapping them.
inline double EaseReciprocal(double now, double target, double seconds) {
    constexpr double kTime = 0.05;
    return target + (now - target) * std::exp(-seconds / kTime);
}

// The clean camera turned, about itself, to face from the drawn eye the point
// `reciprocal` places along its aim: what the crosshair and the gun, drawn from
// the drawn eye, have to point at. With no reciprocal, or no lean, it is the
// clean camera's own aim. A point less than half a metre ahead of the drawn eye,
// or behind it, is taken as half a metre ahead, so the turn has no jump in it and
// at a wall in the face stays at what the lean across the view makes of that.
inline Camera OnTarget(const Camera& clean, const Camera& drawn, double reciprocal) {
    constexpr double kNearestAhead = 0.5;
    if (!(reciprocal > 0)) return clean;
    double lean[3], leanAhead = 0;
    for (int i = 0; i < 3; ++i) lean[i] = double(drawn.position[i]) - clean.position[i], leanAhead += lean[i] * clean.forward[i];
    const double ahead = std::fmax(1.0 / reciprocal - leanAhead, kNearestAhead);
    double to[3], length = 0, facing = 0;
    for (int i = 0; i < 3; ++i) {
        to[i] = clean.forward[i] - (lean[i] - leanAhead * clean.forward[i]) / ahead;
        length += to[i] * to[i];
    }
    length = std::sqrt(length);
    for (int i = 0; i < 3; ++i) to[i] /= length, facing += to[i] * clean.forward[i];
    // The shortest turn from the clean forward f onto `to`: v - (f + to)(v.(f + to)) / (1 + f.to) + 2 to (v.f).
    Camera out = clean;
    const float* const from[3] = {clean.forward, clean.up, clean.right};
    float* const turned[3] = {out.forward, out.up, out.right};
    for (int a = 0; a < 3; ++a) {
        double withForward = 0, withTo = 0;
        for (int i = 0; i < 3; ++i) withForward += double(from[a][i]) * clean.forward[i], withTo += from[a][i] * to[i];
        for (int i = 0; i < 3; ++i)
            turned[a][i] = static_cast<float>(from[a][i] - (clean.forward[i] + to[i]) * (withForward + withTo) / (1 + facing) + 2 * to[i] * withForward);
    }
    return out;
}

// A hud item's world matrix (three axis rows and a position row, each a
// float4), placed off the drawn camera, put back on the clean aim. The hud is
// drawn through the drawn view at its own projection, `tanRatio` = the hud's
// m11 over the world's, so the item is turned by the arc that lands the clean
// aim where the world's projection puts it (core rendering::WeaponPassAxes). It stays
// at the drawn eye, as Unreal 2's held item does (ue2::Wear): a lean moves it
// with the head and never into the hud's near plane.
inline void HudOnAim(const Camera& clean, const Camera& drawn, double tanRatio, float* matrix) {
    float c[3][4] = {}, d[3][4] = {}, weapon[3][4];
    for (int i = 0; i < 3; ++i) {
        c[0][i] = clean.forward[i], c[1][i] = clean.right[i], c[2][i] = clean.up[i];
        d[0][i] = drawn.forward[i], d[1][i] = drawn.right[i], d[2][i] = drawn.up[i];
    }
    ::cameraunlock::rendering::WeaponPassAxes(c, d, tanRatio, weapon);
    // What the clean camera is to the weapon's view (the drawn one turned),
    // the hud's camera is to the drawn view.
    Camera view = drawn;
    for (int i = 0; i < 3; ++i) view.forward[i] = weapon[0][i], view.right[i] = weapon[1][i], view.up[i] = weapon[2][i];
    Camera hud = clean;
    for (float* axis : {hud.forward, hud.right, hud.up}) OntoClean(view, drawn, nullptr, axis);
    for (int i = 0; i < 3; ++i) hud.position[i] = drawn.position[i];
    float scratch[3] = {0, 0, 1};
    for (int row = 0; row < 3; ++row) OntoClean(drawn, hud, nullptr, matrix + 4 * row);
    OntoClean(drawn, hud, matrix + 12, scratch);
}

// How far the crosshair moves, in halves of the screen's width and height with
// y down, to sit where the drawn view's projection (`m00`, `m11`) puts the
// aim: `clean`'s forward as a direction from the drawn eye, so a lean needs the
// camera OnTarget gives.
// False when that is behind the drawn view or far off the screen.
struct ScreenShift {
    float x, y;
};
inline bool CrosshairShift(const Camera& clean, const Camera& drawn, float m00, float m11, ScreenShift& out) {
    constexpr float kFarOff = 4;
    double along = 0, across = 0, up = 0;
    for (int i = 0; i < 3; ++i) {
        along += double(clean.forward[i]) * drawn.forward[i];
        across += double(clean.forward[i]) * drawn.right[i];
        up += double(clean.forward[i]) * drawn.up[i];
    }
    if (!(along > 1e-6)) return false;
    out = {static_cast<float>(m00 * across / along), static_cast<float>(-m11 * up / along)};
    return std::fabs(out.x) < kFarOff && std::fabs(out.y) < kFarOff;
}

// A viewport's left, top, width and height in pixels, as the engine keeps the
// current one.
struct Viewport {
    std::int32_t x, y, width, height;
};
// `ui`, the viewport the UI is drawn in, moved by `shift`. The UI's viewport is
// in the middle of the screen but need not cover it: at 32:9 it is the middle
// third, so the screen is the viewport and as much again as is left of it.
inline Viewport Moved(const Viewport& ui, const ScreenShift& shift) {
    const auto moved = [](std::int32_t at, std::int32_t size, float halves) {
        return at + static_cast<std::int32_t>(std::lround(halves * (2 * at + size) / 2));
    };
    return {moved(ui.x, ui.width, shift.x), moved(ui.y, ui.height, shift.y), ui.width, ui.height};
}

// The vertical FOV, in degrees, a projection's m11 gives; 0 for one that is not a projection.
inline double VerticalFovDeg(float m11) {
    if (!(m11 > 0) || !std::isfinite(m11)) return 0;
    return 2.0 * std::atan(1.0 / m11) * detail::kRadToDeg;
}

}  // namespace uht::four_a
