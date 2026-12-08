// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <utility>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Burnout Paradise draws through vertex shaders that take the camera baked
// into each object's own constants; no view matrix is uploaded on its own.
// Two kinds of upload carry the camera, both four registers:
//
// - A projection, a 4x4 in Direct3D's row-vector convention (clip = view *
//   projection), to c0 and c128 in the menus' 3D scenes
//   (burnout-paradise-the-ultimate-box-headtracking's notes, "Engine
//   findings"). The head pose goes on as projection' = H * projection.
// - In the city, only a packed per-object transform (c0, c12, c140, about 130
//   a frame, measured 2026-11-05): rows 0 to 2 are the object-to-view
//   transform's rows (right, up, depth, each with its translation in .w),
//   the first two already scaled by the projection's x and y scales, and row
//   3 holds the depth's own constants (a, b, the sign of w, 0). The rows of a
//   sample are orthogonal with lengths 1.815, 2.420 and 1.000, the 4:3 frame's
//   two scales. The head pose goes on between: rows' = D * H^T * D^-1 * rows,
//   with D the two scales (H^T as H is row-vector), and row 3 as it came.
//
// The pose code is handed a clean view at the origin looking along its own X,
// so what comes back is the head's turn and lean in the view's own frame
// (shared frame: centimetres, X forward, Y right, Z up).
namespace uht::criterion::projection {

namespace cu = ::cameraunlock::unreal;

inline constexpr int kFloats = 16;

// A perspective projection in Direct3D's row-vector layout: it scales x and y
// alone, its w column is (0, 0, about +-1, 0), so w is the view's depth and
// nothing else, and it moves nothing ([3][0] and [3][1] are 0; an off-centre
// one may carry [2][0] and [2][1]). A packed transform's [3][3] is 0 too, but
// its w column is a translation (IsPacked).
inline bool IsPerspective(const float p[kFloats]) {
    for (int i = 0; i < kFloats; ++i)
        if (!std::isfinite(p[i])) return false;
    for (const int i : {1, 2, 3, 4, 6, 7, 12, 13})
        if (std::fabs(p[i]) > 1e-4f) return false;
    const float w = std::fabs(p[11]);
    return std::fabs(p[15]) < 1e-3f && w > 0.5f && w < 2.0f && std::fabs(p[0]) > 1e-3f && std::fabs(p[5]) > 1e-3f;
}

// The shape the dev build's census counts: [3][3] 0 and a large [2][3], which
// projections and most packed transforms share.
inline bool LooksPerspective(const float p[kFloats]) { return std::fabs(p[15]) < 1e-3f && std::fabs(p[11]) > 0.5f; }

// The main view's projection is the one whose width and height scales differ;
// the square 90 degree one is the reflection cubemap's, which stays put.
inline bool IsSquare(const float p[kFloats]) { return std::fabs(std::fabs(p[0]) - std::fabs(p[5])) < 1e-3f; }

// The view's horizontal field of view in degrees, from its x scale.
inline double FovXDegFromScale(double sx) {
    constexpr double kDeg = 180.0 / 3.14159265358979323846;
    return 2.0 * std::atan(1.0 / sx) * kDeg;
}

// The projection's horizontal field of view in degrees.
inline double FovXDeg(const float p[kFloats]) { return FovXDegFromScale(std::fabs(static_cast<double>(p[0]))); }

// The head's transform in the clean view's space, as a row-vector 4x4 that
// takes a point from the clean view into the head's: its turn `rotation` and
// lean `location` (shared frame), with `unitsPerMetre` of the game's in a
// metre. The view's axes are taken as the projection draws them: +X to the
// right of the screen when [0][0] is positive, +Y up when [1][1] is, and the
// view looks along +Z when [2][3] is positive.
inline void Head(const Vec3& location, const Rot& rotation, double unitsPerMetre, const float p[kFloats], float h[kFloats]) {
    const double sx = p[0] < 0 ? -1.0 : 1.0;
    const double sy = p[5] < 0 ? -1.0 : 1.0;
    const double sz = p[11] < 0 ? -1.0 : 1.0;
    // A shared-frame vector in the view's coordinates.
    const auto toView = [&](const cu::FVector& v, double out[3]) {
        out[0] = sx * v.Y;
        out[1] = sy * v.Z;
        out[2] = sz * v.X;
    };
    const cu::FQuat4d q = cu::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    double right[3], up[3], fwd[3], eye[3];
    toView(cu::QuatRotateVec(q, {0, 1, 0}), right);
    toView(cu::QuatRotateVec(q, {0, 0, 1}), up);
    toView(cu::QuatRotateVec(q, {1, 0, 0}), fwd);
    const double units = unitsPerMetre / 100.0;
    toView({location.x * units, location.y * units, location.z * units}, eye);
    // The head's coordinates of a point are its offsets from the eye along
    // the head's axes, each signed as the clean view's own axis is.
    const double* columns[3] = {right, up, fwd};
    const double signs[3] = {sx, sy, sz};
    for (int c = 0; c < 3; ++c) {
        double t = 0;
        for (int r = 0; r < 3; ++r) {
            const double v = signs[c] * columns[c][r];
            h[r * 4 + c] = static_cast<float>(v);
            t += eye[r] * v;
        }
        h[12 + c] = static_cast<float>(-t);
    }
    h[3] = h[7] = h[11] = 0.0f;
    h[15] = 1.0f;
}

// A packed per-object transform: row 3 is (a, b, +-1, 0), with a the depth
// scale (about 1, never 0) and b the depth offset (minus the near plane's
// share). A projection's row 3 is (0, 0, b, 0), so the two never meet.
inline bool IsPacked(const float p[kFloats]) {
    for (int i = 0; i < kFloats; ++i)
        if (!std::isfinite(p[i])) return false;
    return std::fabs(p[15]) < 1e-4f && std::fabs(std::fabs(p[14]) - 1.0f) < 1e-3f && std::fabs(p[12]) > 0.5f && std::fabs(p[12]) < 2.0f &&
           p[13] < 0.0f && p[13] > -10.0f;
}

// A packed transform's x and y scales, as its first two rows' lengths over the
// depth row's (an object's own uniform scale cancels). False when its three
// rows are not orthogonal (an object scaled unevenly), so they cannot be read.
inline bool PackedScales(const float p[kFloats], double& sx, double& sy) {
    const auto dot = [&](int a, int b) {
        return static_cast<double>(p[a * 4]) * p[b * 4] + static_cast<double>(p[a * 4 + 1]) * p[b * 4 + 1] +
               static_cast<double>(p[a * 4 + 2]) * p[b * 4 + 2];
    };
    const double l0 = std::sqrt(dot(0, 0)), l1 = std::sqrt(dot(1, 1)), l2 = std::sqrt(dot(2, 2));
    if (!(l0 > 1e-6 && l1 > 1e-6 && l2 > 1e-6)) return false;
    constexpr double kSkew = 1e-3;
    if (std::fabs(dot(0, 1)) > kSkew * l0 * l1 || std::fabs(dot(0, 2)) > kSkew * l0 * l2 || std::fabs(dot(1, 2)) > kSkew * l1 * l2) return false;
    sx = l0 / l2;
    sy = l1 / l2;
    return true;
}

// The head's transform for a packed transform whose w is its depth row
// (row 3's sign +1, the only kind measured on a main view), as Head gives it
// for a projection drawing x to the right, y up and depth ahead.
inline void PackedHead(const Vec3& location, const Rot& rotation, double unitsPerMetre, float h[kFloats]) {
    float axes[kFloats] = {};
    axes[0] = 1.0f;
    axes[5] = 1.0f;
    axes[11] = 1.0f;
    Head(location, rotation, unitsPerMetre, axes, h);
}

// Which packed camera is the main view's. Each frame tallies the readable
// packed transforms by camera (depth constants and scales, within kScaleTolerance);
// at the frame's end the camera with the most becomes the main one for the
// next frame, so no draw order, early upload or odd object decides it. Only a
// non-square camera whose w is its depth (sign +1) can be the main one.
class MainCamera {
public:
    static constexpr int kCameras = 8;
    static constexpr double kScaleTolerance = 0.02;

    // Counts one readable packed transform with scales sx, sy.
    void Tally(const float p[kFloats], double sx, double sy) {
        if (p[14] != 1.0f || std::fabs(sx - sy) < 1e-3 * sx) return;
        for (int i = 0; i < count_; ++i)
            if (Same(tally_[i], p, sx, sy)) {
                ++tally_[i].uploads;
                return;
            }
        if (count_ == kCameras) return;
        tally_[count_++] = {p[12], p[13], sx, sy, 1};
    }

    // Ends a frame: the camera tallied most is the main one from now, or none
    // when nothing was tallied.
    void EndFrame() {
        int best = -1;
        for (int i = 0; i < count_; ++i)
            if (best < 0 || tally_[i].uploads > tally_[best].uploads) best = i;
        valid_ = best >= 0;
        if (valid_) main_ = tally_[best];
        count_ = 0;
    }

    bool Valid() const { return valid_; }
    double Sx() const { return main_.sx; }
    double Sy() const { return main_.sy; }
    // Its depth constants: clip z is A * depth + B.
    double A() const { return main_.a; }
    double B() const { return main_.b; }

    // Whether a packed transform is drawn by the main camera: its depth
    // constants match, and its scales do too where they can be read (an object
    // scaled a little unevenly reads close; another camera reads far off).
    bool Draws(const float p[kFloats], bool readable, double sx, double sy) const {
        if (!valid_ || p[14] != 1.0f || p[12] != main_.a || p[13] != main_.b) return false;
        return !readable || (std::fabs(sx - main_.sx) <= kScaleTolerance * main_.sx && std::fabs(sy - main_.sy) <= kScaleTolerance * main_.sy);
    }

private:
    struct Camera {
        float a, b;
        double sx, sy;
        unsigned uploads;
    };
    static bool Same(const Camera& c, const float p[kFloats], double sx, double sy) {
        return c.a == p[12] && c.b == p[13] && std::fabs(sx - c.sx) <= kScaleTolerance * c.sx && std::fabs(sy - c.sy) <= kScaleTolerance * c.sy;
    }
    Camera tally_[kCameras] = {};
    int count_ = 0;
    Camera main_ = {};
    bool valid_ = false;
};

// The packed transform `p` with the head transform `h` (row-vector, view to
// head) put between its view and its projection scales `sx`, `sy`: rows 0 to
// 2 become D * H^T * D^-1 * rows, with the translation in .w carried as a
// point's; row 3 is left as it came.
inline void PosePacked(const float h[kFloats], const float p[kFloats], double sx, double sy, float out[kFloats]) {
    const double d[3] = {sx, sy, 1.0};
    double view[3][4];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) view[r][c] = p[r * 4 + c] / d[r];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) {
            // Row r of H^T is column r of H; its last entry is H's translation.
            double v = 0;
            for (int k = 0; k < 3; ++k) v += static_cast<double>(h[k * 4 + r]) * view[k][c];
            if (c == 3) v += h[12 + r];
            out[r * 4 + c] = static_cast<float>(d[r] * v);
        }
    for (int c = 0; c < 4; ++c) out[12 + c] = p[12 + c];
}

// The other passes of the city take the camera whole, each as a 4x4 shader
// constant of its own (the sky dome's worldViewProj, the coronas'
// viewProjectionMatrix, the particles' gWorldViewProjection, SSAO's
// g_ViewProjNoTranslation and g_invVPNoTranslation, the headlight pool's
// g_clipToHeadlight; read from the game's own shaders' constant tables). The
// head pose goes on them in clip space: with P the camera's projection as a
// row-vector 4x4 (clip = view * P, clip x = sx x, y = sy y, z = a depth + b,
// w = depth), a point's posed clip is clip * Q with Q = P^-1 * H * P, so a
// matrix into clip becomes M * Q and one out of clip Q^-1 * M.

// The projection of scales sx, sy and depth constants a, b, row-vector.
inline void ClipProjection(double sx, double sy, double a, double b, double p[kFloats]) {
    for (int i = 0; i < kFloats; ++i) p[i] = 0;
    p[0] = sx;
    p[5] = sy;
    p[10] = a;
    p[11] = 1;
    p[14] = b;
}

// out = a * b, row-vector 4x4s in double.
inline void MulD(const double a[kFloats], const double b[kFloats], double out[kFloats]) {
    double t[kFloats];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += a[r * 4 + k] * b[k * 4 + c];
            t[r * 4 + c] = s;
        }
    for (int i = 0; i < kFloats; ++i) out[i] = t[i];
}

// The inverse of `m` by Gauss-Jordan with partial pivoting; false when it is singular.
inline bool Invert(const double m[kFloats], double out[kFloats]) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            a[r][c] = m[r * 4 + c];
            a[r][c + 4] = r == c ? 1.0 : 0.0;
        }
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        if (std::fabs(a[pivot][c]) < 1e-12) return false;
        if (pivot != c)
            for (int k = 0; k < 8; ++k) std::swap(a[c][k], a[pivot][k]);
        const double inv = 1.0 / a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] *= inv;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f == 0) continue;
            for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
    return true;
}

// Q = P^-1 * H * P for the projection of sx, sy, a, b and the head transform
// `h` (row-vector, view to head, as PackedHead gives it). False when the
// projection cannot be inverted (b is 0).
inline bool ClipPose(const float h[kFloats], double sx, double sy, double a, double b, double q[kFloats]) {
    double p[kFloats], pinv[kFloats], hd[kFloats];
    ClipProjection(sx, sy, a, b, p);
    if (!Invert(p, pinv)) return false;
    for (int i = 0; i < kFloats; ++i) hd[i] = h[i];
    MulD(pinv, hd, q);
    MulD(q, p, q);
    return true;
}

// How a shader reads a 4x4 constant: as four rows of a row-vector matrix
// (out = v.x * c0 + v.y * c1 + v.z * c2 + v.w * c3), or as its four columns
// (out.i = dot(c_i, v)).
enum class Layout { kRows, kColumns };

// The constant `c` as the row-vector matrix it holds.
inline void AsRows(const float c[kFloats], Layout layout, double m[kFloats]) {
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) m[r * 4 + k] = layout == Layout::kRows ? c[r * 4 + k] : c[k * 4 + r];
}

// The row-vector matrix `m` as a constant of `layout`.
inline void FromRows(const double m[kFloats], Layout layout, float c[kFloats]) {
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) c[r * 4 + k] = static_cast<float>(layout == Layout::kRows ? m[r * 4 + k] : m[k * 4 + r]);
}

// Whether the row-vector matrix `m` takes points into a perspective camera's
// clip space: its x, y and w columns are orthogonal (any similarity before
// the camera keeps them so), and its z column is a times the w column plus b
// in the last row. Gives that camera's scales and depth constants.
inline bool IntoClipShape(const double m[kFloats], double& sx, double& sy, double& a, double& b) {
    for (int i = 0; i < kFloats; ++i)
        if (!std::isfinite(m[i])) return false;
    const auto dot = [&](int i, int j) { return m[i] * m[j] + m[4 + i] * m[4 + j] + m[8 + i] * m[8 + j]; };
    const double l0 = std::sqrt(dot(0, 0)), l1 = std::sqrt(dot(1, 1)), l3 = std::sqrt(dot(3, 3));
    if (!(l0 > 1e-6 && l1 > 1e-6 && l3 > 1e-6)) return false;
    constexpr double kSkew = 2e-3;
    if (std::fabs(dot(0, 1)) > kSkew * l0 * l1 || std::fabs(dot(0, 3)) > kSkew * l0 * l3 || std::fabs(dot(1, 3)) > kSkew * l1 * l3) return false;
    a = dot(2, 3) / (l3 * l3);
    for (int r = 0; r < 3; ++r)
        if (std::fabs(m[r * 4 + 2] - a * m[r * 4 + 3]) > kSkew * std::fabs(a) * l3 + 1e-6) return false;
    b = m[14] - a * m[15];
    if (!(std::fabs(a) > 1e-3) || !(std::fabs(b) > 1e-9)) return false;
    sx = l0 / l3;
    sy = l1 / l3;
    return true;
}

// out = a * b, row-vector 4x4s.
inline void Mul(const float a[kFloats], const float b[kFloats], float out[kFloats]) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += static_cast<double>(a[r * 4 + k]) * b[k * 4 + c];
            out[r * 4 + c] = static_cast<float>(s);
        }
}

}  // namespace uht::criterion::projection
