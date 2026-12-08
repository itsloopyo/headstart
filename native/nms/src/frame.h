// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstring>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where a No Man's Sky camera meets the shared view frame (view_types.h). A
// camera's transform is five rows of four floats, the first four of them the
// right, up and BACKWARD axes and the position in metres
// (no-mans-sky-headtracking's notes "Axis signs are all VERIFIED in
// game": a forward lean added along row 2 unnegated moved the camera back
// until the row was read as pointing behind the eye). right x up = back, so the
// frame is right-handed; the shared one (X forward, Y right, Z up) is
// left-handed, and a camera vector (x, y, z) is the shared (-z, x, y).
//
// The game has no fixed world up (a planet is a sphere): the game's +y, which
// the shared frame reads as up, is up nowhere in particular. Where the
// explorer walks on a surface the view is first turned so that the up they
// walk on is the game's +y (Level), and a world yaw then turns about it; the
// lean is laid on the view's own axes ([position] basis).
namespace uht::nms {

inline constexpr int kRowFloats = 20;

struct SharedView {
    Vec3 location;
    Rot rotation;
};

namespace detail {

namespace cu = ::cameraunlock::unreal;

inline cu::FVector Across(const float* v) { return {-double(v[2]), double(v[0]), double(v[1])}; }

inline void Back(const cu::FVector& v, double scale, float* out) {
    out[0] = static_cast<float>(v.Y * scale);
    out[1] = static_cast<float>(v.Z * scale);
    out[2] = static_cast<float>(-v.X * scale);
}

inline double Dot(const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

inline cu::FVector Normal(const cu::FVector& v) {
    const double n = std::sqrt(Dot(v, v));
    return {v.X / n, v.Y / n, v.Z / n};
}

}  // namespace detail

inline constexpr double kRadToDeg = 57.29577951308232;

// Whether `rows` hold a camera: finite, unit right, up and back at right
// angles, and a finite position. A block mid-write fails it and is left alone.
inline bool IsCameraRows(const float* rows) {
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(rows[i])) return false;
    const float* axes[3] = {rows, rows + 4, rows + 8};
    for (const float* a : axes) {
        const double len = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
        if (std::fabs(len - 1.0) > 1e-3) return false;
    }
    const auto dot = [](const float* a, const float* b) { return double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]; };
    if (!(std::fabs(dot(rows, rows + 4)) <= 1e-3 && std::fabs(dot(rows, rows + 8)) <= 1e-3 && std::fabs(dot(rows + 4, rows + 8)) <= 1e-3))
        return false;
    // Right-handed, as ToEngine writes them: right x up = back. A mirrored
    // block passes every test above and would be drawn mirrored.
    const float* r = rows;
    const float* u = rows + 4;
    const double cross[3] = {double(r[1]) * u[2] - double(r[2]) * u[1], double(r[2]) * u[0] - double(r[0]) * u[2],
                             double(r[0]) * u[1] - double(r[1]) * u[0]};
    return cross[0] * rows[8] + cross[1] * rows[9] + cross[2] * rows[10] > 0.99;
}

inline SharedView ToShared(const float* rows) {
    using namespace detail;
    const float forward[3] = {-rows[8], -rows[9], -rows[10]};
    const cu::FVector f = Normal(Across(forward));
    const cu::FVector up = Normal(Across(rows + 4));
    const double yaw = std::atan2(f.Y, f.X) * kRadToDeg;
    const double pitch = std::atan2(f.Z, std::sqrt(f.X * f.X + f.Y * f.Y)) * kRadToDeg;
    const cu::FQuat4d level = cu::QuatFromEulerDeg(pitch, yaw, 0);
    const cu::FVector right0 = cu::QuatRotateVec(level, {0, 1, 0});
    const cu::FVector up0 = cu::QuatRotateVec(level, {0, 0, 1});
    const double roll = std::atan2(Dot(up, right0), Dot(up, up0)) * kRadToDeg;
    const cu::FVector at = Across(rows + 12);
    return {{at.X * 100.0, at.Y * 100.0, at.Z * 100.0}, {pitch, yaw, roll}};
}

// `clean` with its basis and position replaced by the posed view's; each
// row's fourth float and the fifth row are kept.
inline void ToEngine(const SharedView& v, const float* clean, float* out) {
    using namespace detail;
    std::memcpy(out, clean, kRowFloats * sizeof(float));
    const cu::FQuat4d q = cu::QuatFromEulerDeg(v.rotation.pitch, v.rotation.yaw, v.rotation.roll);
    Back(cu::QuatRotateVec(q, {0, 1, 0}), 1.0, out);
    Back(cu::QuatRotateVec(q, {0, 0, 1}), 1.0, out + 4);
    Back(cu::QuatRotateVec(q, {-1, 0, 0}), 1.0, out + 8);
    Back({v.location.x, v.location.y, v.location.z}, 0.01, out + 12);
}

// The shortest turn of the game's world that takes the direction `up` to
// the game's +y, as a matrix: a view turned by it and posed with a world yaw
// turns about `up` and pitches from the plane across it, so its horizon stays
// level wherever the explorer stands (no-mans-sky-headtracking
// src/camera/camera_math.h:117-139 ComposeTrackedRows, which turned the yaw
// about the walking up itself).
struct Level {
    double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};
// How near straight down `up` may be before the shortest turn is taken as a
// half turn about x: the formula divides by 1 + cos of the angle.
inline constexpr double kHalfTurnWithin = 1e-6;
inline Level LevelFor(const float* up) {
    Level l;
    // Made unit again in double: a float's rounding would leave the turn a
    // little off a rotation.
    const double n = std::sqrt(double(up[0]) * up[0] + double(up[1]) * up[1] + double(up[2]) * up[2]);
    const double u[3] = {up[0] / n, up[1] / n, up[2] / n};
    const double c = u[1];
    if (1.0 + c < kHalfTurnWithin) {
        l.m[1][1] = l.m[2][2] = -1;
        return l;
    }
    // Rodrigues with k = up x (0, 1, 0), unnormalised: R = I + [k] + [k]^2 / (1 + c).
    const double k[3] = {-u[2], 0, u[0]};
    const double K[3][3] = {{0, -k[2], k[1]}, {k[2], 0, -k[0]}, {-k[1], k[0], 0}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double kk = 0;
            for (int a = 0; a < 3; ++a) kk += K[i][a] * K[a][j];
            l.m[i][j] = (i == j ? 1.0 : 0.0) + K[i][j] + kk / (1.0 + c);
        }
    return l;
}

namespace detail {

inline void Turn(const double (&m)[3][3], bool back, const float* v, float* out) {
    double r[3];
    for (int i = 0; i < 3; ++i) r[i] = back ? m[0][i] * v[0] + m[1][i] * v[1] + m[2][i] * v[2] : m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2];
    for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(r[i]);
}

}  // namespace detail

// `rows` with their right, up and back axes turned by `l`; the position, each
// row's fourth float and the fifth row are kept, so a pose worked out from it
// moves the eye by an offset in the turned frame.
inline void ToLevel(const Level& l, const float* rows, float* out) {
    std::memcpy(out, rows, kRowFloats * sizeof(float));
    for (int a = 0; a < 3; ++a) detail::Turn(l.m, false, rows + 4 * a, out + 4 * a);
}

// The rows drawn from `levelled`, which ToLevel made of `clean`, back in the
// game's world: the axes turned back, and the eye moved from the clean one by
// the offset the pose put on, turned back.
inline void FromLevel(const Level& l, const float* clean, const float* levelled, float* out) {
    std::memcpy(out, levelled, kRowFloats * sizeof(float));
    for (int a = 0; a < 3; ++a) detail::Turn(l.m, true, levelled + 4 * a, out + 4 * a);
    const float offset[3] = {levelled[12] - clean[12], levelled[13] - clean[13], levelled[14] - clean[14]};
    float back[3];
    detail::Turn(l.m, true, offset, back);
    for (int i = 0; i < 3; ++i) out[12 + i] = clean[12 + i] + back[i];
}

inline bool SameView(const SharedView& a, const SharedView& b) {
    return a.location.x == b.location.x && a.location.y == b.location.y && a.location.z == b.location.z && a.rotation.pitch == b.rotation.pitch &&
           a.rotation.yaw == b.rotation.yaw && a.rotation.roll == b.rotation.roll;
}

// The commit's pose step: `clean` turned level by `level` and read into the
// shared frame, `pose` moving that view, and the rows drawn from it turned back
// into `drawn`. False, with `drawn` left alone, when the pose left the view as
// it was. The eye is not turned: only the offset the pose puts on it is.
template <class Pose>
bool PoseOnLevel(const Level& level, const float* clean, Pose&& pose, float* drawn) {
    float levelled[kRowFloats];
    ToLevel(level, clean, levelled);
    SharedView v = ToShared(levelled);
    const SharedView start = v;
    pose(v);
    if (SameView(v, start)) return false;
    float drawnLevelled[kRowFloats];
    ToEngine(v, levelled, drawnLevelled);
    FromLevel(level, clean, drawnLevelled, drawn);
    return true;
}

// Where the posed view draws the direction the clean view draws at `from`, both
// as normalised device coordinates (-1 left and bottom, +1 right and top), for
// a vertical FOV and an aspect (width over height) the two views share. The
// direction is taken at infinity: the depth of what the game marked there is
// not read, so a lean leaves an error of lean / distance (a few pixels across a
// room, none at range).
struct Ndc {
    bool valid = false;
    float x = 0, y = 0;
};
inline Ndc Reproject(const float* clean, const float* drawn, double vfovDeg, double aspect, double fromX, double fromY) {
    Ndc out;
    if (!(vfovDeg > 0) || !(aspect > 0)) return out;
    const double tanV = std::tan(0.5 * vfovDeg / kRadToDeg);
    if (!(tanV > 0)) return out;
    const double right = fromX * tanV * aspect, up = fromY * tanV;
    double dir[3];
    for (int i = 0; i < 3; ++i) dir[i] = right * clean[i] + up * clean[4 + i] - clean[8 + i];
    const double x = dir[0] * drawn[0] + dir[1] * drawn[1] + dir[2] * drawn[2];
    const double y = dir[0] * drawn[4] + dir[1] * drawn[5] + dir[2] * drawn[6];
    const double z = -(dir[0] * drawn[8] + dir[1] * drawn[9] + dir[2] * drawn[10]);
    // Well in front only: a point near the eye plane ends as a huge or NaN offset.
    if (z < 0.1) return out;
    out.x = static_cast<float>(x / z / (tanV * aspect));
    out.y = static_cast<float>(y / z / tanV);
    out.valid = std::isfinite(out.x) && std::isfinite(out.y);
    return out;
}

// The clean aim, the clean view's centre, where the posed view draws it.
inline Ndc ProjectAim(const float* clean, const float* drawn, double vfovDeg, double aspect) {
    return Reproject(clean, drawn, vfovDeg, aspect, 0, 0);
}

}  // namespace uht::nms
