// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The Odyssey engine's frame and the shared one (view_types.h). The world is
// in metres, right-handed with Z up. A camera keeps its orientation as a
// quaternion (w, x, y, z) taking OpenGL's camera axes (X right, Y up, looking
// down -Z) into the world: the draw multiplies the view by the inverse turn
// (glRotatef by minus twice acos(w) about (x, y, z)) and then moves by minus
// the position. Swapping X and Y gives the shared frame (X forward when the
// camera faces +Y, Y right, Z up), which is left-handed, as the swap makes it.
namespace uht::odyssey {

constexpr double kDegToRad = kPi / 180.0;

using namespace ::uht::vec;

struct Quat {
    double w = 1, x = 0, y = 0, z = 0;
};

// The turn by b, then by a.
inline Quat Mul(const Quat& a, const Quat& b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Quat Conj(const Quat& q) { return {q.w, -q.x, -q.y, -q.z}; }

// v turned by the unit quaternion q.
inline V3 Turn(const Quat& q, const V3& v) {
    const cameraunlock::unreal::FVector r = cameraunlock::unreal::QuatRotateVec({q.x, q.y, q.z, q.w}, {v.x, v.y, v.z});
    return {r.X, r.Y, r.Z};
}

// The camera's axes in the world.
struct Axes {
    V3 forward, right, up;
};
inline Axes AxesOf(const Quat& q) { return {Turn(q, {0, 0, -1}), Turn(q, {1, 0, 0}), Turn(q, {0, 1, 0})}; }

inline Vec3 ToSharedPoint(const V3& a) { return {a.y * kCmPerMetre, a.x * kCmPerMetre, a.z * kCmPerMetre}; }
inline V3 FromSharedPoint(const Vec3& s) { return {s.y / kCmPerMetre, s.x / kCmPerMetre, s.z / kCmPerMetre}; }
// A direction: the same swap, with no scale.
inline Vec3 ToSharedDirection(const V3& a) { return {a.y, a.x, a.z}; }
inline V3 FromSharedDirection(const Vec3& s) { return {s.y, s.x, s.z}; }

namespace detail {

// The unit quaternion of the rotation whose matrix has these columns (Shepperd's method).
inline Quat FromColumns(const V3& c0, const V3& c1, const V3& c2) {
    const double m00 = c0.x, m10 = c0.y, m20 = c0.z, m01 = c1.x, m11 = c1.y, m21 = c1.z, m02 = c2.x, m12 = c2.y, m22 = c2.z;
    const double trace = m00 + m11 + m22;
    Quat q;
    if (trace > 0) {
        const double s = std::sqrt(trace + 1.0) * 2;
        q = {0.25 * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s};
    } else if (m00 > m11 && m00 > m22) {
        const double s = std::sqrt(1.0 + m00 - m11 - m22) * 2;
        q = {(m21 - m12) / s, 0.25 * s, (m01 + m10) / s, (m02 + m20) / s};
    } else if (m11 > m22) {
        const double s = std::sqrt(1.0 + m11 - m00 - m22) * 2;
        q = {(m02 - m20) / s, (m01 + m10) / s, 0.25 * s, (m12 + m21) / s};
    } else {
        const double s = std::sqrt(1.0 + m22 - m00 - m11) * 2;
        q = {(m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25 * s};
    }
    const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    return {q.w / n, q.x / n, q.y / n, q.z / n};
}

}  // namespace detail

// The camera's turn in the shared frame: the rotation taking the shared view
// axes (forward, right, up) to where the camera points them.
inline Rot ToSharedRot(const Quat& q) {
    const Axes a = AxesOf(q);
    const Vec3 f = ToSharedDirection(a.forward), r = ToSharedDirection(a.right), u = ToSharedDirection(a.up);
    const Quat s = detail::FromColumns({f.x, f.y, f.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z});
    const cameraunlock::unreal::FRotator rot = cameraunlock::unreal::QuatToRotator({s.x, s.y, s.z, s.w});
    return {rot.Pitch, rot.Yaw, rot.Roll};
}

// The camera's orientation for a shared-frame turn.
inline Quat FromSharedRot(const Rot& r) {
    const cameraunlock::unreal::FQuat4d s = cameraunlock::unreal::QuatFromEulerDeg(r.pitch, r.yaw, r.roll);
    const auto axis = [&s](double x, double y, double z) {
        const cameraunlock::unreal::FVector v = cameraunlock::unreal::QuatRotateVec(s, {x, y, z});
        return FromSharedDirection({v.X, v.Y, v.Z});
    };
    const V3 forward = axis(1, 0, 0), right = axis(0, 1, 0), up = axis(0, 0, 1);
    // OpenGL's camera X is right, Y up and Z behind.
    return detail::FromColumns(right, up, Scale(forward, -1));
}

// `offset` [right, up, ahead] in metres from `at`, along the level heading of
// a view whose forward is `forward`, with world up.
inline V3 AlongHeading(const V3& at, const V3& forward, const double (&offset)[3]) {
    const double n = std::sqrt(forward.x * forward.x + forward.y * forward.y);
    const V3 ahead = n > 1e-6 ? V3{forward.x / n, forward.y / n, 0} : V3{0, 1, 0};
    const V3 right{ahead.y, -ahead.x, 0};
    return {at.x + right.x * offset[0] + ahead.x * offset[2], at.y + right.y * offset[0] + ahead.y * offset[2], at.z + offset[1]};
}

// How far first person's view pitches up or down from level with the mouse.
constexpr double kMostMousePitchDeg = 80;

// First person's pitch `pitch` turned `degrees` (up positive) by the mouse,
// held within kMostMousePitchDeg so a push past the limit does not wind up.
inline double MousePitched(double pitch, double degrees) { return std::clamp(pitch + degrees, -kMostMousePitchDeg, kMostMousePitchDeg); }

// Where the segment from `a` to `b` first enters the box from `low` to
// `high`, as a fraction of the way; nothing when it misses or starts inside.
// `face` is set to the axis (0 X, 1 Y, 2 Z) of the face it enters by.
inline std::optional<double> EntersBox(const V3& a, const V3& b, const V3& low, const V3& high, int* face = nullptr) {
    const double from[3] = {a.x, a.y, a.z}, step[3] = {b.x - a.x, b.y - a.y, b.z - a.z};
    const double lo[3] = {low.x, low.y, low.z}, hi[3] = {high.x, high.y, high.z};
    bool inside = true;
    double enter = 0, leave = 1;
    int by = 0;
    for (int i = 0; i < 3; ++i) {
        if (from[i] < lo[i] || from[i] > hi[i]) inside = false;
        if (step[i] == 0) {
            if (from[i] < lo[i] || from[i] > hi[i]) return std::nullopt;
            continue;
        }
        double t0 = (lo[i] - from[i]) / step[i], t1 = (hi[i] - from[i]) / step[i];
        if (t0 > t1) std::swap(t0, t1);
        if (t0 > enter) {
            enter = t0;
            by = i;
        }
        leave = (std::min)(leave, t1);
        if (enter > leave) return std::nullopt;
    }
    if (inside) return std::nullopt;
    if (face) *face = by;
    return enter;
}

// A box in its own frame, placed and turned in the world: `back` takes a
// world offset from `at` into the box's frame.
struct TurnedBox {
    V3 at;
    Quat back;
    V3 low, high;
};
// The box a model keeps: its place, its turn (w x y z, taking the box's frame
// into the world) and its own box, as floats; nothing when a value is not
// finite, the turn is not near unit length or the box is inside out (low
// above high, as an empty box is kept).
inline std::optional<TurnedBox> BoxOf(const float (&place)[3], const float (&turn)[4], const float (&low)[3], const float (&high)[3]) {
    for (const float v : {place[0], place[1], place[2], turn[0], turn[1], turn[2], turn[3], low[0], low[1], low[2], high[0], high[1], high[2]})
        if (!std::isfinite(v)) return std::nullopt;
    for (int i = 0; i < 3; ++i)
        if (low[i] > high[i]) return std::nullopt;
    const double n = std::sqrt(double(turn[0]) * turn[0] + double(turn[1]) * turn[1] + double(turn[2]) * turn[2] + double(turn[3]) * turn[3]);
    if (n < 0.5 || n > 1.5) return std::nullopt;
    return TurnedBox{{place[0], place[1], place[2]}, Conj({turn[0] / n, turn[1] / n, turn[2] / n, turn[3] / n}), {low[0], low[1], low[2]}, {high[0], high[1], high[2]}};
}
// Where the world segment from `a` to `b` first enters `box`, as a fraction
// of the way, and the world normal of the face it enters by (either facing).
struct BoxEntry {
    double fraction = 0;
    V3 normal;
};
inline std::optional<BoxEntry> EntersBox(const TurnedBox& box, const V3& a, const V3& b) {
    int face = 0;
    const std::optional<double> t = EntersBox(Turn(box.back, Sub(a, box.at)), Turn(box.back, Sub(b, box.at)), box.low, box.high, &face);
    if (!t) return std::nullopt;
    const V3 axis{face == 0 ? 1.0 : 0.0, face == 1 ? 1.0 : 0.0, face == 2 ? 1.0 : 0.0};
    return BoxEntry{*t, Turn(Conj(box.back), axis)};
}

}  // namespace uht::odyssey
