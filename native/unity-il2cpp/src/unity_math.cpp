// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "unity_math.h"

#include <algorithm>
#include <cmath>

#include <cameraunlock/math/angle_utils.h>

namespace uht::unity {

using ::cameraunlock::math::kPi;

Quaternion Mul(const Quaternion& a, const Quaternion& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y + a.y * b.w + a.z * b.x - a.x * b.z,
            a.w * b.z + a.z * b.w + a.x * b.y - a.y * b.x, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quaternion Inverse(const Quaternion& q) { return {-q.x, -q.y, -q.z, q.w}; }

Quaternion Yaw(float degrees) {
    const double half = degrees * kPi / 360.0;
    return {0, static_cast<float>(std::sin(half)), 0, static_cast<float>(std::cos(half))};
}

float FacingYaw(const Quaternion& q) {
    Vector3 f = Rotate(q, {0, 0, 1});
    if (f.x * f.x + f.z * f.z < 1e-6f) f = Rotate(q, {0, 1, 0});
    return static_cast<float>(std::atan2(f.x, f.z) * 180.0 / kPi);
}

Quaternion ScaleTurn(const Quaternion& q, float multiplier) {
    const Quaternion p = q.w < 0 ? Quaternion{-q.x, -q.y, -q.z, -q.w} : q;
    const double sinHalf = std::sqrt(double(p.x) * p.x + double(p.y) * p.y + double(p.z) * p.z);
    if (sinHalf < 1e-9) return {0, 0, 0, 1};
    const double half = std::atan2(sinHalf, double(p.w)) * multiplier;
    const double k = std::sin(half) / sinHalf;
    return {static_cast<float>(p.x * k), static_cast<float>(p.y * k), static_cast<float>(p.z * k), static_cast<float>(std::cos(half))};
}

Vector3 Rotate(const Quaternion& q, const Vector3& v) {
    const float x2 = q.x * 2, y2 = q.y * 2, z2 = q.z * 2;
    const float xx = q.x * x2, yy = q.y * y2, zz = q.z * z2;
    const float xy = q.x * y2, xz = q.x * z2, yz = q.y * z2;
    const float wx = q.w * x2, wy = q.w * y2, wz = q.w * z2;
    return {(1 - (yy + zz)) * v.x + (xy - wz) * v.y + (xz + wy) * v.z,
            (xy + wz) * v.x + (1 - (xx + zz)) * v.y + (yz - wx) * v.z,
            (xz - wy) * v.x + (yz + wx) * v.y + (1 - (xx + yy)) * v.z};
}

LocalPose ToLocal(const Vector3& cameraPosition, const Quaternion& cameraRotation, const Vector3& eye, const Quaternion& tracked) {
    const Quaternion back = Inverse(cameraRotation);
    return {Rotate(back, {eye.x - cameraPosition.x, eye.y - cameraPosition.y, eye.z - cameraPosition.z}), Mul(back, tracked)};
}

void FromLocal(const LocalPose& pose, const Vector3& position, const Quaternion& rotation, Vector3& eye, Quaternion& tracked) {
    const Vector3 offset = Rotate(rotation, pose.offset);
    eye = {position.x + offset.x, position.y + offset.y, position.z + offset.z};
    tracked = Mul(rotation, pose.turn);
}

void BackFromLocal(const LocalPose& pose, const Vector3& eye, const Quaternion& tracked, Vector3& position, Quaternion& rotation) {
    rotation = Mul(tracked, Inverse(pose.turn));
    const Vector3 offset = Rotate(rotation, pose.offset);
    position = {eye.x - offset.x, eye.y - offset.y, eye.z - offset.z};
}

Matrix4x4 Trs(const Vector3& p, const Quaternion& q) {
    Matrix4x4 m{};
    const Vector3 right = Rotate(q, {1, 0, 0}), up = Rotate(q, {0, 1, 0}), fwd = Rotate(q, {0, 0, 1});
    const Vector3 cols[3] = {right, up, fwd};
    for (int c = 0; c < 3; ++c) {
        m.At(0, c) = cols[c].x;
        m.At(1, c) = cols[c].y;
        m.At(2, c) = cols[c].z;
    }
    m.At(0, 3) = p.x;
    m.At(1, 3) = p.y;
    m.At(2, 3) = p.z;
    m.At(3, 3) = 1;
    return m;
}

Matrix4x4 Mul(const Matrix4x4& a, const Matrix4x4& b) {
    Matrix4x4 out{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.At(r, k) * b.At(k, c);
            out.At(r, c) = s;
        }
    return out;
}

Matrix4x4 RigidInverse(const Matrix4x4& m) {
    Matrix4x4 out{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out.At(r, c) = m.At(c, r);
    for (int r = 0; r < 3; ++r) {
        float s = 0;
        for (int k = 0; k < 3; ++k) s += out.At(r, k) * m.At(k, 3);
        out.At(r, 3) = -s;
    }
    out.At(3, 3) = 1;
    return out;
}

Vector3 MultiplyPoint(const Matrix4x4& m, const Vector3& p) {
    return {m.At(0, 0) * p.x + m.At(0, 1) * p.y + m.At(0, 2) * p.z + m.At(0, 3),
            m.At(1, 0) * p.x + m.At(1, 1) * p.y + m.At(1, 2) * p.z + m.At(1, 3),
            m.At(2, 0) * p.x + m.At(2, 1) * p.y + m.At(2, 2) * p.z + m.At(2, 3)};
}

Matrix4x4 WorldToCamera(const Vector3& position, const Quaternion& rotation) {
    Matrix4x4 v = RigidInverse(Trs(position, rotation));
    for (int c = 0; c < 4; ++c) v.At(2, c) = -v.At(2, c);
    return v;
}

LocalPose ToTheRight(const LocalPose& pose, float right) {
    const Vector3 by = Rotate(pose.turn, {right, 0, 0});
    return {{pose.offset.x + by.x, pose.offset.y + by.y, pose.offset.z + by.z}, pose.turn};
}

// What `from` sees of a place that a view fixed at the origin was given.
static Matrix4x4 SeenFrom(const LocalPose& from) {
    return Mul(WorldToCamera(from.offset, from.turn), RigidInverse(WorldToCamera({0, 0, 0}, {0, 0, 0, 1})));
}

Matrix4x4 HeldProjection(const Matrix4x4& own, const Matrix4x4& world, const LocalPose& head) {
    const float x = own.At(0, 0) / world.At(0, 0), y = own.At(1, 1) / world.At(1, 1);
    const Matrix4x4 widen{{x, 0, 0, 0, 0, y, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    const Matrix4x4 narrow{{1 / x, 0, 0, 0, 0, 1 / y, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    return Mul(Mul(own, narrow), Mul(SeenFrom(head), widen));
}

Matrix4x4 HeldFromEye(const Matrix4x4& own, const Matrix4x4& lens, const LocalPose& eye) {
    Matrix4x4 through = own;
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 4; ++c) through.At(r, c) = lens.At(r, c);
    return Mul(through, SeenFrom(eye));
}

Matrix4x4 ViewFrom(const Matrix4x4& view, const Vector3& by) {
    Matrix4x4 out = view;
    for (int r = 0; r < 3; ++r) out.At(r, 3) -= view.At(r, 0) * by.x + view.At(r, 1) * by.y + view.At(r, 2) * by.z;
    return out;
}

bool ViewStands(const Matrix4x4& was, const Matrix4x4& now, const Vector3& by) {
    float went = 0;
    for (int r = 0; r < 3; ++r) went += (now.At(r, 3) - was.At(r, 3)) * (now.At(r, 3) - was.At(r, 3));
    return went < 0.25f * (by.x * by.x + by.y * by.y + by.z * by.z);
}

Matrix4x4 WeaponView(const Matrix4x4& drawnView, const Vector3& aim, float scaleX, float scaleY) {
    double a[3], b[3];
    for (int r = 0; r < 3; ++r) a[r] = double(drawnView.At(r, 0)) * aim.x + double(drawnView.At(r, 1)) * aim.y + double(drawnView.At(r, 2)) * aim.z;
    if (!(a[2] < 0)) return drawnView;
    b[0] = a[0] * scaleX;
    b[1] = a[1] * scaleY;
    b[2] = a[2];
    const double la = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), lb = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
    for (int i = 0; i < 3; ++i) {
        a[i] /= la;
        b[i] /= lb;
    }
    // Rodrigues' rotation by the shortest arc from a to b: I + [v]x + [v]x^2 / (1 + a.b), v = a x b.
    // Both point down -Z, so a.b is above 0.
    const double v[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    const double k = 1.0 / (1.0 + a[0] * b[0] + a[1] * b[1] + a[2] * b[2]);
    const double cross[3][3] = {{0, -v[2], v[1]}, {v[2], 0, -v[0]}, {-v[1], v[0], 0}};
    double turn[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            double square = 0;
            for (int i = 0; i < 3; ++i) square += cross[r][i] * cross[i][c];
            turn[r][c] = (r == c ? 1.0 : 0.0) + cross[r][c] + square * k;
        }
    Matrix4x4 out = drawnView;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            out.At(r, c) = static_cast<float>(turn[r][0] * drawnView.At(0, c) + turn[r][1] * drawnView.At(1, c) + turn[r][2] * drawnView.At(2, c));
    return out;
}

bool CanvasOffsetInParent(const Vector3& canvasScale, const Vector3& parentScale, float& x, float& y) {
    if (!(std::abs(parentScale.x) > 1e-6f) || !(std::abs(parentScale.y) > 1e-6f)) return false;
    x *= canvasScale.x / parentScale.x;
    y *= canvasScale.y / parentScale.y;
    return true;
}

namespace {

// Gauss-Jordan with partial pivoting, row-major out; false for a singular matrix.
bool Invert(const Matrix4x4& m, double inverse[16]) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            a[r][c] = m.At(r, c);
            a[r][4 + c] = r == c ? 1.0 : 0.0;
        }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        for (int r = col + 1; r < 4; ++r)
            if (std::abs(a[r][col]) > std::abs(a[pivot][col])) pivot = r;
        if (!(std::abs(a[pivot][col]) > 1e-12)) return false;
        if (pivot != col)
            for (int c = 0; c < 8; ++c) std::swap(a[col][c], a[pivot][c]);
        const double d = a[col][col];
        for (int c = 0; c < 8; ++c) a[col][c] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double f = a[r][col];
            for (int c = 0; c < 8; ++c) a[r][c] -= f * a[col][c];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) inverse[r * 4 + c] = a[r][4 + c];
    return true;
}

void Unproject(const double m[16], double x, double y, double z, double out[3]) {
    const double w = m[12] * x + m[13] * y + m[14] * z + m[15];
    for (int r = 0; r < 3; ++r) out[r] = (m[r * 4] * x + m[r * 4 + 1] * y + m[r * 4 + 2] * z + m[r * 4 + 3]) / w;
}

}  // namespace

bool PointOnPlane(const Matrix4x4& viewProjection, float ndcX, float ndcY, const Vector3& planePoint, const Vector3& planeNormal,
                  Vector3& hit) {
    // The cosine between the line of sight and the plane's normal below which the canvas is too
    // near edge on to place anything: a small turn would throw the element across it.
    constexpr double kGrazing = 1e-3;
    double inverse[16];
    if (!Invert(viewProjection, inverse)) return false;
    double nearPoint[3], farPoint[3];
    Unproject(inverse, ndcX, ndcY, -1.0, nearPoint);
    Unproject(inverse, ndcX, ndcY, 1.0, farPoint);
    const double n[3] = {planeNormal.x, planeNormal.y, planeNormal.z};
    const double p[3] = {planePoint.x, planePoint.y, planePoint.z};
    const double d[3] = {farPoint[0] - nearPoint[0], farPoint[1] - nearPoint[1], farPoint[2] - nearPoint[2]};
    const double along = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
    const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const double normal = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!(std::abs(along) > kGrazing * length * normal)) return false;
    const double t = ((p[0] - nearPoint[0]) * n[0] + (p[1] - nearPoint[1]) * n[1] + (p[2] - nearPoint[2]) * n[2]) / along;
    if (t < 0.0) return false;
    hit = {static_cast<float>(nearPoint[0] + d[0] * t), static_cast<float>(nearPoint[1] + d[1] * t),
           static_cast<float>(nearPoint[2] + d[2] * t)};
    return true;
}

bool CanvasMove(const Matrix4x4& laidOut, const Matrix4x4& drawn, float ndcX, float ndcY, const Vector3& planePoint,
                const Vector3& planeNormal, Vector3& from, Vector3& to) {
    return PointOnPlane(laidOut, 0, 0, planePoint, planeNormal, from) && PointOnPlane(drawn, ndcX, ndcY, planePoint, planeNormal, to);
}

bool DrawsWholeScreen(int screenW, int screenH, int cameraW, int cameraH, bool texture) {
    return !texture && screenW > 0 && screenH > 0 && cameraW == screenW && cameraH == screenH;
}

bool PointerPixels(bool inFront, float ndcX, float ndcY, const Vector3& inView, float left, float bottom, float width, float height,
                   float margin, float& x, float& y) {
    if (!(width > 2 * margin) || !(height > 2 * margin)) return false;
    if (inFront) {
        x = (ndcX * 0.5f + 0.5f) * width;
        y = (ndcY * 0.5f + 0.5f) * height;
    } else {
        const float dominant = std::max(std::max(std::abs(inView.x), std::abs(inView.y)), 1e-4f);
        x = width * (0.5f + inView.x / dominant);
        y = height * (0.5f + inView.y / dominant);
    }
    x = left + std::clamp(x, margin, width - margin);
    y = bottom + std::clamp(y, margin, height - margin);
    return true;
}

}  // namespace uht::unity
