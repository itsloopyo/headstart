// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "re_frame.h"

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"

namespace uht::re {
namespace {

namespace ue = ::cameraunlock::unreal;

// The engine works in metres, the shared frame in centimetres.
constexpr double kMetresPerCm = 0.01;

ue::FVector Across(const float* v) { return {-v[2], v[0], v[1]}; }

void Back(const ue::FVector& n, double scale, float* out) {
    out[0] = static_cast<float>(n.Y * scale);
    out[1] = static_cast<float>(n.Z * scale);
    out[2] = static_cast<float>(-n.X * scale);
}

double Dot(const ue::FVector& a, const ue::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

double Length(const float* v) { return std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]); }

ue::FVector Normal(ue::FVector v) {
    const double n = std::sqrt(Dot(v, v));
    return {v.X / n, v.Y / n, v.Z / n};
}

}  // namespace

CameraView ToNeutral(const Mat4& w) {
    CameraView view;
    for (int i = 0; i < 3; ++i) view.rowLength[i] = static_cast<float>(Length(w.m[i]));
    const ue::FVector back = Normal(Across(w.m[2]));
    const ue::FVector f{-back.X, -back.Y, -back.Z};
    const ue::FVector up = Normal(Across(w.m[1]));
    const ue::FVector rowZero = Normal(Across(w.m[0]));

    const double yaw = std::atan2(f.Y, f.X) * kRadToDeg;
    const double pitch = std::atan2(f.Z, std::sqrt(f.X * f.X + f.Y * f.Y)) * kRadToDeg;
    const ue::FQuat4d level = ue::QuatFromEulerDeg(pitch, yaw, 0);
    const ue::FVector right0 = ue::QuatRotateVec(level, {0, 1, 0});
    const ue::FVector up0 = ue::QuatRotateVec(level, {0, 0, 1});
    // How far the up row has turned from the unrolled up, about the view.
    const double roll = std::atan2(Dot(up, right0), Dot(up, up0)) * kRadToDeg;
    const ue::FVector right = ue::QuatRotateVec(ue::QuatFromEulerDeg(pitch, yaw, roll), {0, 1, 0});

    view.rotation = {pitch, yaw, roll};
    view.rowZeroSign = Dot(rowZero, right) >= 0 ? 1.f : -1.f;
    const ue::FVector at = Across(w.m[3]);
    view.location = {at.X * kCmPerMetre, at.Y * kCmPerMetre, at.Z * kCmPerMetre};
    return view;
}

Mat4 ToEngine(const Vec3& location, const Rot& rotation, const CameraView& clean, const Mat4& cleanWorld) {
    Mat4 w = cleanWorld;
    const ue::FQuat4d q = ue::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll);
    const ue::FVector forward = ue::QuatRotateVec(q, {1, 0, 0});
    const ue::FVector right = ue::QuatRotateVec(q, {0, 1, 0});
    const ue::FVector up = ue::QuatRotateVec(q, {0, 0, 1});
    Back(right, clean.rowZeroSign * clean.rowLength[0], w.m[0]);
    Back(up, clean.rowLength[1], w.m[1]);
    Back(forward, -clean.rowLength[2], w.m[2]);
    Back({location.x, location.y, location.z}, kMetresPerCm, w.m[3]);
    return w;
}

Aside AsideOf(const Mat4& shot, const Mat4& eye) {
    Aside a;
    for (int i = 0; i < 3; ++i) {
        const float d = shot.m[3][i] - eye.m[3][i];
        a.across += d * shot.m[0][i];
        a.up += d * shot.m[1][i];
    }
    return a;
}

void MoveBack(Mat4& shot, const Aside& aside) {
    for (int i = 0; i < 3; ++i) shot.m[3][i] -= aside.across * shot.m[0][i] + aside.up * shot.m[1][i];
}

Mat4 TransformMatrix(const float position[3], const EngineQuat& rotation) {
    const Quat q = FromEngine(rotation);
    const ue::FVector axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Mat4 m{};
    for (int row = 0; row < 3; ++row) {
        const ue::FVector turned = ue::QuatRotateVec(q, axes[row]);
        m.m[row][0] = static_cast<float>(turned.X);
        m.m[row][1] = static_cast<float>(turned.Y);
        m.m[row][2] = static_cast<float>(turned.Z);
    }
    for (int i = 0; i < 3; ++i) m.m[3][i] = position[i];
    m.m[3][3] = 1.f;
    return m;
}

Quat EngineTurn(const Quat& n) { return {-n.Y, -n.Z, n.X, n.W}; }

Rot CameraRotation(const Quat& e) {
    // EngineTurn's inverse: the axis comes back as (z, -x, -y).
    const ue::FRotator r = ue::QuatToRotator({e.Z, -e.X, -e.Y, e.W});
    return {r.Pitch, r.Yaw, r.Roll};
}

Quat CameraQuat(const Rot& rotation) { return EngineTurn(ue::QuatFromEulerDeg(rotation.pitch, rotation.yaw, rotation.roll)); }

double FacingYaw(const Quat& body) {
    const ue::FVector face = ue::QuatRotateVec(body, {0, 0, 1});
    return std::atan2(face.X, -face.Z) * kRadToDeg;
}

void TurnNeckAndHead(const NeckAndHead& b, const Quat& turn, double neckShare, Quat& neckLocal, Quat& headLocal) {
    using ue::QuatInv;
    using ue::QuatMul;
    const Quat neckTurn = ue::QuatScaleTurn(turn, neckShare);
    const Quat headTurn = ue::QuatNormalized(QuatMul(turn, QuatInv(neckTurn)));
    // About the joint: P^-1 T P L keeps the parent and turns the joint's world rotation P L by T.
    const auto about = [](const Quat& parent, const Quat& local, const Quat& t) {
        return ue::QuatNormalized(QuatMul(QuatMul(QuatMul(QuatInv(parent), t), parent), local));
    };
    neckLocal = about(b.neckParent, b.neckLocal, neckTurn);
    headLocal = about(QuatMul(neckTurn, b.headParent), b.headLocal, headTurn);
}

void TurnChain(const std::vector<Quat>& parents, const std::vector<Quat>& locals, const std::vector<double>& shares, const Quat& turn,
               std::vector<Quat>& out) {
    using ue::QuatInv;
    using ue::QuatMul;
    out.resize(locals.size());
    Quat done{0, 0, 0, 1};
    double share = 0;
    for (std::size_t k = 0; k < locals.size(); ++k) {
        share += shares[k];
        const Quat upTo = k + 1 == locals.size() ? ue::QuatNormalized(turn) : ue::QuatScaleTurn(turn, share);
        const Quat step = ue::QuatNormalized(QuatMul(upTo, QuatInv(done)));
        // The parent has already been turned by `done`; P^-1 T P L turns the joint's world rotation P L by T.
        const Quat parent = QuatMul(done, parents[k]);
        out[k] = ue::QuatNormalized(QuatMul(QuatMul(QuatMul(QuatInv(parent), step), parent), locals[k]));
        done = upTo;
    }
}

Quat ViewTurn(const Mat4& clean, const Mat4& drawn, double multiplier) {
    double c[3][3], d[3][3];
    for (int i = 0; i < 3; ++i) {
        const double lc = Length(clean.m[i]), ld = Length(drawn.m[i]);
        for (int j = 0; j < 3; ++j) c[i][j] = clean.m[i][j] / lc, d[i][j] = drawn.m[i][j] / ld;
    }
    // The rows are row vectors, so the turn taking column vectors from clean's
    // axes to drawn's is r = sum over rows of d_i c_i^T.
    double r[3][3];
    for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 3; ++k) r[j][k] = c[0][k] * d[0][j] + c[1][k] * d[1][j] + c[2][k] * d[2][j];
    const double cosAngle = std::fmax(-1.0, std::fmin(1.0, (r[0][0] + r[1][1] + r[2][2] - 1.0) / 2.0));
    double axis[3] = {r[2][1] - r[1][2], r[0][2] - r[2][0], r[1][0] - r[0][1]};
    const double twoSin = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (twoSin < 1e-9) return {0, 0, 0, 1};
    const double half = std::acos(cosAngle) * multiplier / 2;
    const double s = std::sin(half) / twoSin;
    return {axis[0] * s, axis[1] * s, axis[2] * s, std::cos(half)};
}

namespace {

Mat4 Times(const Mat4& a, const Mat4& b) {
    Mat4 out{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k) out.m[r][c] += a.m[r][k] * b.m[k][c];
    return out;
}

// An affine matrix's inverse: the basis rows inverted, then the position.
Mat4 InverseAffine(const Mat4& w) {
    const float(&m)[4][4] = w.m;
    const double det = double(m[0][0]) * (double(m[1][1]) * m[2][2] - double(m[1][2]) * m[2][1]) -
                       double(m[0][1]) * (double(m[1][0]) * m[2][2] - double(m[1][2]) * m[2][0]) +
                       double(m[0][2]) * (double(m[1][0]) * m[2][1] - double(m[1][1]) * m[2][0]);
    Mat4 out{};
    const auto cof = [&](int r0, int c0, int r1, int c1) { return double(m[r0][c0]) * m[r1][c1] - double(m[r0][c1]) * m[r1][c0]; };
    out.m[0][0] = static_cast<float>(cof(1, 1, 2, 2) / det);
    out.m[0][1] = static_cast<float>(-cof(0, 1, 2, 2) / det);
    out.m[0][2] = static_cast<float>(cof(0, 1, 1, 2) / det);
    out.m[1][0] = static_cast<float>(-cof(1, 0, 2, 2) / det);
    out.m[1][1] = static_cast<float>(cof(0, 0, 2, 2) / det);
    out.m[1][2] = static_cast<float>(-cof(0, 0, 1, 2) / det);
    out.m[2][0] = static_cast<float>(cof(1, 0, 2, 1) / det);
    out.m[2][1] = static_cast<float>(-cof(0, 0, 2, 1) / det);
    out.m[2][2] = static_cast<float>(cof(0, 0, 1, 1) / det);
    for (int c = 0; c < 3; ++c)
        out.m[3][c] = -(m[3][0] * out.m[0][c] + m[3][1] * out.m[1][c] + m[3][2] * out.m[2][c]);
    out.m[3][3] = 1.f;
    return out;
}

}  // namespace

Mat4 Repin(const Mat4& clean, const Mat4& drawn) { return Times(InverseAffine(drawn), clean); }

Mat4 RepinAt(const Mat4& camera, const Mat4& clean, const Mat4& drawn) {
    return Times(Times(InverseAffine(camera), clean), Times(InverseAffine(drawn), camera));
}

bool SameCamera(const Mat4& a, const Mat4& b) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (std::fabs(a.m[r][c] - b.m[r][c]) > (r == 3 ? 1e-4f : 1e-5f)) return false;
    return true;
}

Mat4 RepinView(const Mat4& view, const Mat4& clean, const Mat4& drawn) { return Times(view, Times(clean, InverseAffine(drawn))); }

Mat4 RepinViewProj(const Mat4& viewProj, const Mat4& camera, const Mat4& clean, const Mat4& drawn) {
    return Times(RepinAt(camera, clean, drawn), viewProj);
}

bool ViewOf(const Mat4& world, const Mat4& view, float turn, float metres) {
    const Mat4 product = Times(world, view);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            if (!(std::fabs(product.m[r][c] - (r == c ? 1.f : 0.f)) <= turn)) return false;
    return Length(product.m[3]) <= metres;
}

bool WithinAFrame(const Mat4& a, const Mat4& b) { return ViewOf(a, InverseAffine(b), kFrameTurn, kFrameMove); }

void MovePoint(const Mat4& m, const float p[3], float out[3]) {
    for (int c = 0; c < 3; ++c) out[c] = p[0] * m.m[0][c] + p[1] * m.m[1][c] + p[2] * m.m[2][c] + m.m[3][c];
}

}  // namespace uht::re
