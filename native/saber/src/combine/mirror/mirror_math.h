// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

// Matrices here are D3DX's: row-major, row vectors, p_clip = p * View * Proj.

namespace uht::saber::combine::mirror {

struct Vec3 {
    float x, y, z;
};

struct Mat4 {
    float m[4][4];
};

// A plane n.p + d = 0 with n of unit length. The reflective face is the side n
// points to.
struct Plane {
    Vec3 n;
    float d;
};

inline Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 Scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float Length(Vec3 a) { return std::sqrt(Dot(a, a)); }
inline Vec3 Normalize(Vec3 a) { return Scale(a, 1.0f / Length(a)); }

inline Plane PlaneFromPointNormal(Vec3 point, Vec3 normal) {
    const Vec3 n = Normalize(normal);
    return {n, -Dot(n, point)};
}

inline float SignedDistance(const Plane& p, Vec3 v) { return Dot(p.n, v) + p.d; }

inline Mat4 Multiply(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a.m[i][k] * b.m[k][j];
            r.m[i][j] = s;
        }
    }
    return r;
}

inline Vec3 TransformPoint(Vec3 p, const Mat4& m) {
    const float x = p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0];
    const float y = p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1];
    const float z = p.x * m.m[0][2] + p.y * m.m[1][2] + p.z * m.m[2][2] + m.m[3][2];
    const float w = p.x * m.m[0][3] + p.y * m.m[1][3] + p.z * m.m[2][3] + m.m[3][3];
    return {x / w, y / w, z / w};
}

// The general inverse, by cofactors. The caller owns that `m` is invertible.
inline Mat4 Inverse(const Mat4& m) {
    const float* a = &m.m[0][0];
    float inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    Mat4 r;
    for (int i = 0; i < 16; ++i) (&r.m[0][0])[i] = inv[i] / det;
    return r;
}

// A direction carried through the rotation part of `m`.
inline Vec3 RotateDirection(Vec3 d, const Mat4& m) {
    return {d.x * m.m[0][0] + d.y * m.m[1][0] + d.z * m.m[2][0],
            d.x * m.m[0][1] + d.y * m.m[1][1] + d.z * m.m[2][1],
            d.x * m.m[0][2] + d.y * m.m[1][2] + d.z * m.m[2][2]};
}

// A direction carried back through the rotation part of a rigid `m`.
inline Vec3 UnrotateDirection(Vec3 d, const Mat4& m) {
    return {d.x * m.m[0][0] + d.y * m.m[0][1] + d.z * m.m[0][2],
            d.x * m.m[1][0] + d.y * m.m[1][1] + d.z * m.m[1][2],
            d.x * m.m[2][0] + d.y * m.m[2][1] + d.z * m.m[2][2]};
}

// One step, `dt` seconds long, of a low-pass filter on a unit direction with
// time constant `tau` seconds, the same at any frame rate.
inline Vec3 SmoothDirection(Vec3 held, Vec3 now, float dt, float tau) {
    const float blend = 1.0f - std::exp(-dt / tau);
    return Normalize(Add(held, Scale(Sub(now, held), blend)));
}

// The eye and the axes of a rigid view matrix (rotation plus translation), the
// rows of its inverse.
inline Vec3 ViewRight(const Mat4& v) { return {v.m[0][0], v.m[1][0], v.m[2][0]}; }
inline Vec3 ViewUp(const Mat4& v) { return {v.m[0][1], v.m[1][1], v.m[2][1]}; }
inline Vec3 ViewForward(const Mat4& v) { return {v.m[0][2], v.m[1][2], v.m[2][2]}; }
inline Vec3 ViewEye(const Mat4& v) {
    const Vec3 sum = Add(Add(Scale(ViewRight(v), v.m[3][0]), Scale(ViewUp(v), v.m[3][1])),
                         Scale(ViewForward(v), v.m[3][2]));
    return Scale(sum, -1.0f);
}

// What D3DXMatrixReflect builds: maps every point to its mirror image across
// the plane, and leaves the plane's own points where they are.
inline Mat4 ReflectionMatrix(const Plane& p) {
    const float a = p.n.x, b = p.n.y, c = p.n.z, d = p.d;
    Mat4 r{};
    r.m[0][0] = 1 - 2 * a * a; r.m[0][1] = -2 * b * a;    r.m[0][2] = -2 * c * a;    r.m[0][3] = 0;
    r.m[1][0] = -2 * a * b;    r.m[1][1] = 1 - 2 * b * b; r.m[1][2] = -2 * c * b;    r.m[1][3] = 0;
    r.m[2][0] = -2 * a * c;    r.m[2][1] = -2 * b * c;    r.m[2][2] = 1 - 2 * c * c; r.m[2][3] = 0;
    r.m[3][0] = -2 * a * d;    r.m[3][1] = -2 * b * d;    r.m[3][2] = -2 * c * d;    r.m[3][3] = 1;
    return r;
}

// What D3DXMatrixLookAtLH builds.
inline Mat4 LookAtLH(Vec3 eye, Vec3 at, Vec3 up) {
    const Vec3 z = Normalize(Sub(at, eye));
    const Vec3 x = Normalize(Cross(up, z));
    const Vec3 y = Cross(z, x);
    Mat4 m{};
    m.m[0][0] = x.x; m.m[0][1] = y.x; m.m[0][2] = z.x;
    m.m[1][0] = x.y; m.m[1][1] = y.y; m.m[1][2] = z.y;
    m.m[2][0] = x.z; m.m[2][1] = y.z; m.m[2][2] = z.z;
    m.m[3][0] = -Dot(x, eye); m.m[3][1] = -Dot(y, eye); m.m[3][2] = -Dot(z, eye);
    m.m[3][3] = 1.0f;
    return m;
}

// What D3DXMatrixPerspectiveFovLH builds, given tan(fov_y / 2) rather than the
// angle.
inline Mat4 PerspectiveLH(float tan_half_y, float aspect, float zn, float zf) {
    const float ys = 1.0f / tan_half_y;
    Mat4 m{};
    m.m[0][0] = ys / aspect;
    m.m[1][1] = ys;
    m.m[2][2] = zf / (zf - zn);
    m.m[2][3] = 1.0f;
    m.m[3][2] = -zn * zf / (zf - zn);
    return m;
}

// The camera a mirror is drawn through: a proper camera at the eye reflected in
// the glass, looking through the middle of the glass, with a frustum just wide
// enough to take in every glass vertex and a near plane just short of the
// nearest. Seen from the reflected eye, the world beyond the glass is what the
// eye sees in it, so the glass samples the frame at its own projection through
// this camera. The engine culls with the camera's fov, aspect and near, so
// everything the glass cannot show is never drawn. Handing the engine a
// mirrored (left-handed) view instead breaks more than winding: the shading of
// the sky and the mud comes out black.
struct MirrorCamera {
    Mat4 view;
    float tan_half_y;
    float aspect;  // tan of the half angle across, over tan of the half angle up
    float near_clip;
};

inline MirrorCamera MakeMirrorCamera(Vec3 eye, const Plane& glass, const Vec3* vertices, int count,
                                     float margin) {
    const Vec3 mirror_eye = TransformPoint(eye, ReflectionMatrix(glass));
    Vec3 centre = {0.0f, 0.0f, 0.0f};
    for (int i = 0; i < count; ++i) centre = Add(centre, vertices[i]);
    centre = Scale(centre, 1.0f / static_cast<float>(count));

    MirrorCamera c{};
    c.view = LookAtLH(mirror_eye, centre, {0.0f, 1.0f, 0.0f});
    float tx = 0.0f, ty = 0.0f, zmin = 0.0f;
    for (int i = 0; i < count; ++i) {
        const Vec3 v = TransformPoint(vertices[i], c.view);
        tx = std::fmax(tx, std::fabs(v.x / v.z));
        ty = std::fmax(ty, std::fabs(v.y / v.z));
        zmin = i == 0 ? v.z : std::fmin(zmin, v.z);
    }
    c.tan_half_y = ty * margin;
    c.aspect = tx / ty;
    c.near_clip = zmin * 0.9f;
    return c;
}

}  // namespace uht::saber::combine::mirror
