// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "sw_math.h"

#include <utility>

#include <cameraunlock/unreal/ue_math.h>

namespace uht::stormworks {

namespace {

constexpr double kUnitTolerance = 1e-3;
constexpr double kMinDepthOffset = 1e-6;

void Row(const double* m, int r, double out[4]) {
    out[0] = m[r];
    out[1] = m[4 + r];
    out[2] = m[8 + r];
    out[3] = m[12 + r];
}

void SetRow(double* m, int r, const double v[4]) {
    m[r] = v[0];
    m[4 + r] = v[1];
    m[8 + r] = v[2];
    m[12 + r] = v[3];
}

double Dot3(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

double Det3(const double* r0, const double* r1, const double* r2) {
    return r0[0] * (r1[1] * r2[2] - r1[2] * r2[1]) - r0[1] * (r1[0] * r2[2] - r1[2] * r2[0]) +
           r0[2] * (r1[0] * r2[1] - r1[1] * r2[0]);
}

bool Orthonormal(const double* r0, const double* r1, const double* r2) {
    return std::fabs(Dot3(r0, r0) - 1.0) < kUnitTolerance && std::fabs(Dot3(r1, r1) - 1.0) < kUnitTolerance &&
           std::fabs(Dot3(r2, r2) - 1.0) < kUnitTolerance && std::fabs(Dot3(r0, r1)) < kUnitTolerance &&
           std::fabs(Dot3(r0, r2)) < kUnitTolerance && std::fabs(Dot3(r1, r2)) < kUnitTolerance &&
           std::fabs(std::fabs(Det3(r0, r1, r2)) - 1.0) < kUnitTolerance;
}

// World to shared and back (sw_math.h): shared = (world z, world x, world y).
Vec3 ToSharedAxes(const double* w) { return {w[2], w[0], w[1]}; }
void ToWorldAxes(const Vec3& s, double* w) {
    w[0] = s.y;
    w[1] = s.z;
    w[2] = s.x;
}

double Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// The forward, right and up axes of a rotator in the shared frame, through
// core's ue_math (Unreal's FRotationMatrix convention).
void AxesFromRot(const Rot& rot, Vec3& f, Vec3& r, Vec3& u) {
    ::cameraunlock::unreal::FVector forward, right, up;
    ::cameraunlock::unreal::AxesFromRotator({rot.pitch, rot.yaw, rot.roll}, forward, right, up);
    f = {forward.X, forward.Y, forward.Z};
    r = {right.X, right.Y, right.Z};
    u = {up.X, up.Y, up.Z};
}

}  // namespace

bool mat4::Invert(double* out, const double* m) {
    // Gauss-Jordan elimination with partial pivoting on [m | I]. The inverse
    // of the transpose is the transpose of the inverse, so the storage order
    // of m does not matter.
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            a[r][c] = m[r * 4 + c];
            a[r][c + 4] = r == c ? 1.0 : 0.0;
        }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        for (int r = col + 1; r < 4; ++r)
            if (std::fabs(a[r][col]) > std::fabs(a[pivot][col])) pivot = r;
        const double p = a[pivot][col];
        if (p == 0.0 || !std::isfinite(p)) return false;
        if (pivot != col)
            for (int c = 0; c < 8; ++c) std::swap(a[pivot][c], a[col][c]);
        for (int c = 0; c < 8; ++c) a[col][c] /= p;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double f = a[r][col];
            if (f == 0.0) continue;
            for (int c = 0; c < 8; ++c) a[r][c] -= f * a[col][c];
        }
    }
    double inv[16];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            inv[r * 4 + c] = a[r][c + 4];
            if (!std::isfinite(inv[r * 4 + c])) return false;
        }
    for (int i = 0; i < 16; ++i) out[i] = inv[i];
    return true;
}

bool SplitViewProj(const double* m, PerspectiveSplit& out) {
    double m0[4], m1[4], m2[4], m3[4];
    Row(m, 0, m0);
    Row(m, 1, m1);
    Row(m, 2, m2);
    Row(m, 3, m3);

    // Rows of P * V: m3 = -v2, m0 = a*v0 + jx*v2, m1 = b*v1 + jy*v2, m2 = c*v2 + d*(0,0,0,1).
    const double v2[4] = {-m3[0], -m3[1], -m3[2], -m3[3]};
    if (std::fabs(Dot3(v2, v2) - 1.0) > kUnitTolerance) return false;
    const double jx = Dot3(m0, v2);
    const double jy = Dot3(m1, v2);
    double v0[4], v1[4];
    for (int i = 0; i < 4; ++i) {
        v0[i] = m0[i] - jx * v2[i];
        v1[i] = m1[i] - jy * v2[i];
    }
    const double a = std::sqrt(Dot3(v0, v0));
    const double b = std::sqrt(Dot3(v1, v1));
    if (!(a > 0.0) || !(b > 0.0)) return false;
    for (int i = 0; i < 4; ++i) {
        v0[i] /= a;
        v1[i] /= b;
    }
    if (!Orthonormal(v0, v1, v2)) return false;
    const double c = Dot3(m2, v2);
    const double d = m2[3] - c * v2[3];
    const double residual[3] = {m2[0] - c * v2[0], m2[1] - c * v2[1], m2[2] - c * v2[2]};
    if (std::sqrt(Dot3(residual, residual)) > kUnitTolerance * (std::fabs(c) + 1.0)) return false;
    // d is -2 * near for the game's infinite far plane (-0.05), and one
    // recovered from a singular P comes back as rounding noise rather than 0.
    if (std::fabs(d) < kMinDepthOffset) return false;

    mat4::Identity(out.V);
    SetRow(out.V, 0, v0);
    SetRow(out.V, 1, v1);
    SetRow(out.V, 2, v2);
    for (double& e : out.P) e = 0.0;
    out.P[0] = a;
    out.P[8] = jx;
    out.P[5] = b;
    out.P[9] = jy;
    out.P[10] = c;
    out.P[14] = d;
    out.P[11] = -1.0;
    out.aspect = b / a;
    return true;
}

bool IsRigid(const double* v) {
    if (v[3] != 0.0 || v[7] != 0.0 || v[11] != 0.0 || std::fabs(v[15] - 1.0) > 1e-9) return false;
    double r0[4], r1[4], r2[4];
    Row(v, 0, r0);
    Row(v, 1, r1);
    Row(v, 2, r2);
    return Orthonormal(r0, r1, r2);
}

void EyeOf(const double* v, double eye[3]) {
    for (int i = 0; i < 3; ++i) eye[i] = -(v[i * 4] * v[12] + v[i * 4 + 1] * v[13] + v[i * 4 + 2] * v[14]);
}

bool Near3(const double* v, const double* ref, double tolerance) {
    for (int i = 0; i < 3; ++i)
        if (std::fabs(v[i] - ref[i]) > tolerance + 1e-5 * std::fabs(ref[i])) return false;
    return true;
}

Basis BasisOfView(const double* v) {
    Basis b;
    for (int i = 0; i < 3; ++i) {
        b.right[i] = v[i * 4];
        b.up[i] = v[i * 4 + 1];
        b.forward[i] = -v[i * 4 + 2];
    }
    EyeOf(v, b.eye);
    return b;
}

void ViewOfBasis(const Basis& b, double* v) {
    mat4::Identity(v);
    for (int i = 0; i < 3; ++i) {
        v[i * 4] = b.right[i];
        v[i * 4 + 1] = b.up[i];
        v[i * 4 + 2] = -b.forward[i];
    }
    for (int r = 0; r < 3; ++r) v[12 + r] = -(v[r] * b.eye[0] + v[4 + r] * b.eye[1] + v[8 + r] * b.eye[2]);
}

void ToShared(const Basis& b, Vec3& eye, Rot& view) {
    const Vec3 f = ToSharedAxes(b.forward), r = ToSharedAxes(b.right), u = ToSharedAxes(b.up);
    const ::cameraunlock::unreal::FRotator turned =
        ::cameraunlock::unreal::RotatorFromAxes({f.x, f.y, f.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z});
    view = {turned.Pitch, turned.Yaw, turned.Roll};
    const Vec3 e = ToSharedAxes(b.eye);
    eye = {e.x * kCmPerMetre, e.y * kCmPerMetre, e.z * kCmPerMetre};
}

void TurnCameraFields(const double* h, float right[3], float up[3], float forward[3], double eye[3]) {
    Basis clean;
    for (int i = 0; i < 3; ++i) {
        clean.right[i] = right[i];
        clean.up[i] = up[i];
        clean.forward[i] = forward[i];
        clean.eye[i] = eye[i];
    }
    double v[16], drawn[16];
    ViewOfBasis(clean, v);
    mat4::Mul(drawn, h, v);
    const Basis b = BasisOfView(drawn);
    for (int i = 0; i < 3; ++i) {
        right[i] = static_cast<float>(b.right[i]);
        up[i] = static_cast<float>(b.up[i]);
        forward[i] = static_cast<float>(b.forward[i]);
        eye[i] = b.eye[i];
    }
}

void Drawn(const Vec3& eye, const Rot& view, double worldEye[3], double worldForward[3]) {
    Vec3 f, r, u;
    AxesFromRot(view, f, r, u);
    ToWorldAxes({eye.x / kCmPerMetre, eye.y / kCmPerMetre, eye.z / kCmPerMetre}, worldEye);
    ToWorldAxes(f, worldForward);
}

void EyeDelta(const Rot& cleanView, const Vec3& cleanEye, const Rot& drawnView, const Vec3& drawnEye, double* h) {
    Vec3 cf, cr, cu, df, dr, du;
    AxesFromRot(cleanView, cf, cr, cu);
    AxesFromRot(drawnView, df, dr, du);
    // GL eye space's x, y and z are the camera's right, up and back.
    const Vec3 clean[3] = {cr, cu, {-cf.x, -cf.y, -cf.z}};
    const Vec3 drawn[3] = {dr, du, {-df.x, -df.y, -df.z}};
    const Vec3 move = {(drawnEye.x - cleanEye.x) / kCmPerMetre, (drawnEye.y - cleanEye.y) / kCmPerMetre, (drawnEye.z - cleanEye.z) / kCmPerMetre};
    mat4::Identity(h);
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) h[c * 4 + r] = Dot(drawn[r], clean[c]);
        h[12 + r] = -Dot(drawn[r], move);
    }
}

void Refov(const double* p, double gameVerticalDeg, double drawnVerticalDeg, double* out) {
    mat4::Copy(out, p);
    if (drawnVerticalDeg == gameVerticalDeg) return;
    const double k = std::tan(gameVerticalDeg * kDeg / 2.0) / std::tan(drawnVerticalDeg * kDeg / 2.0);
    out[0] = p[0] * k;
    out[5] = p[5] * k;
}

void Correction(const double* drawnP, const double* delta, const double* gameP, double* out) {
    double inv[16], hp[16];
    mat4::Invert(inv, gameP);
    mat4::Mul(hp, delta, inv);
    mat4::Mul(out, drawnP, hp);
}

bool IsMenuFov(double verticalDeg) {
    // Wide enough for the decompose's low bits, far narrower than the gap to
    // 60, the nearest FOV a setting can hold.
    constexpr double kTolerance = 0.05;
    return std::fabs(verticalDeg - 180.0 / kPi) < kTolerance;
}

bool UnzoomedFov::Observe(double p5) {
    constexpr double kSettingMinDeg = 60.0;
    constexpr double kSettingMaxDeg = 110.0;
    constexpr double kWholeDegreeTolerance = 0.01;
    // P[5] comes out of a decompose of float uploads, so it wobbles in its low
    // bits as the camera turns; a zoom animation moves it by far more.
    constexpr double kSteadyTolerance = 1e-5;
    constexpr int kSteadyFramesRequired = 3;

    steadyFrames_ = std::fabs(p5 - lastP5_) < kSteadyTolerance * p5 ? steadyFrames_ + 1 : 1;
    lastP5_ = p5;
    if (steadyFrames_ != kSteadyFramesRequired) return false;
    const double degrees = VerticalFovDeg(p5);
    const double whole = std::round(degrees);
    if (std::fabs(degrees - whole) > kWholeDegreeTolerance || whole < kSettingMinDeg || whole > kSettingMaxDeg || whole == degrees_)
        return false;
    degrees_ = whole;
    return true;
}

bool HudProjectionScale(const double* m, double& sx, double& sy) {
    const bool hud = m[15] == 1.0 && m[3] == 0.0 && m[7] == 0.0 && m[11] == 0.0 && m[12] == 0.0 && m[13] == 0.0 && m[1] == 0.0 &&
                     m[4] == 0.0 && m[5] == 1.0 && m[0] > 0.0;
    sx = hud ? m[0] : 0.0;
    sy = hud ? m[5] : 0.0;
    return hud;
}

bool IsCentredReticleQuad(const float* v) {
    constexpr float kMaxReticleQuadSize = 0.1f;
    constexpr float kQuadCentringTolerance = 1e-5f;
    return v[0] == v[5] && v[0] > 0.0f && v[0] < kMaxReticleQuadSize && v[1] == 0.0f && v[2] == 0.0f && v[4] == 0.0f && v[6] == 0.0f &&
           std::fabs(v[12] + 0.5f * v[0]) < kQuadCentringTolerance && std::fabs(v[13] + 0.5f * v[5]) < kQuadCentringTolerance;
}

bool ProjectCleanForward(const double* p, const double* delta, double& ndcX, double& ndcY) {
    // Clean forward in eye space is (0, 0, -1, 0); its drawn clip position is
    // P * H * forward, minus column 2 of H pushed through P.
    constexpr double kMinClipW = 1e-3;
    double dir[4], clip[4];
    for (int r = 0; r < 4; ++r) dir[r] = -delta[8 + r];
    for (int r = 0; r < 4; ++r) {
        clip[r] = 0.0;
        for (int c = 0; c < 4; ++c) clip[r] += p[c * 4 + r] * dir[c];
    }
    if (clip[3] < kMinClipW) return false;
    ndcX = clip[0] / clip[3];
    ndcY = clip[1] / clip[3];
    return true;
}

bool IsViewportMap(const double* x) {
    constexpr double kZero = 1e-4;
    const double scale = std::fabs(x[0]) + std::fabs(x[5]) + 1.0;
    // Row 0 reads no clip y and row 1 no clip x; rows 2 and 3 read neither.
    // Row 0's and row 1's clip z terms are left out: a map built on the
    // projection without its sub-pixel jitter has a jitter's worth there.
    const int zeros[] = {4, 1, 2, 6, 3, 7};
    for (int i : zeros)
        if (!(std::fabs(x[i]) < kZero * scale)) return false;
    return std::fabs(x[0]) > kZero && std::fabs(x[5]) > kZero;
}

}  // namespace uht::stormworks
