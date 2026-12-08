// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The mirror's camera: the reflection across the glass, and the camera at the
// reflected eye that a mirror's picture is drawn through. Matrices are built the way
// D3DXMatrixLookAtLH and D3DXMatrixPerspectiveFovLH build them, so what is
// checked here is what the engine is handed.

#include "combine/mirror/mirror_math.h"

#include "test_support.h"

#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace uht::saber::combine::mirror;
using saber_test::Check;
using saber_test::CheckClose;

namespace {

struct Clip {
    float x, y, z, w;
};

Clip ToClip(Vec3 p, const Mat4& m) {
    return {p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0],
            p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1],
            p.x * m.m[0][2] + p.y * m.m[1][2] + p.z * m.m[2][2] + m.m[3][2],
            p.x * m.m[0][3] + p.y * m.m[1][3] + p.z * m.m[2][3] + m.m[3][3]};
}

void CheckVec(Vec3 a, Vec3 b, const char* what) {
    const bool ok = std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f
                    && std::fabs(a.z - b.z) < 1e-4f;
    Check(ok, what);
    if (!ok) {
        std::printf("        got (%.5f %.5f %.5f), expected (%.5f %.5f %.5f)\n", a.x, a.y, a.z,
                    b.x, b.y, b.z);
    }
}

float Determinant3(const Mat4& m) {
    return m.m[0][0] * (m.m[1][1] * m.m[2][2] - m.m[1][2] * m.m[2][1])
           - m.m[0][1] * (m.m[1][0] * m.m[2][2] - m.m[1][2] * m.m[2][0])
           + m.m[0][2] * (m.m[1][0] * m.m[2][1] - m.m[1][1] * m.m[2][0]);
}

// A door mirror: glass 1 m to the eye's left and a little ahead, turned so its
// face looks back along the truck towards the eye.
const Vec3 kEye = {0.0f, 2.0f, 0.0f};
const Vec3 kGlass = {-1.0f, 2.0f, 0.5f};
const Vec3 kGlassFacing = {0.3f, 0.0f, -1.0f};

void ReflectionTests() {
    std::printf("ReflectionMatrix\n");
    const Plane glass = PlaneFromPointNormal(kGlass, kGlassFacing);
    const Mat4 r = ReflectionMatrix(glass);

    CheckVec(TransformPoint(kGlass, r), kGlass, "a point on the glass stays where it is");
    const Vec3 in_front = Add(kGlass, Scale(glass.n, 2.0f));
    CheckVec(TransformPoint(in_front, r), Sub(kGlass, Scale(glass.n, 2.0f)),
             "a point 2 m in front of the glass lands 2 m behind it");
    const Vec3 twice = TransformPoint(TransformPoint(kEye, r), r);
    CheckVec(twice, kEye, "reflecting twice is the identity");
    Check(Determinant3(r) < 0.0f, "a reflection turns handedness over");
}

void ViewAxesTests() {
    std::printf("ViewEye and the view axes\n");
    const Vec3 eye = {3.0f, 2.0f, -4.0f};
    const Mat4 view = LookAtLH(eye, {5.0f, 1.0f, 2.0f}, {0.0f, 1.0f, 0.0f});
    CheckVec(ViewEye(view), eye, "the eye comes back out of the view matrix");
    CheckVec(ViewForward(view), Normalize(Sub({5.0f, 1.0f, 2.0f}, eye)),
             "forward is the direction the eye looks");
    CheckVec(TransformPoint(Add(eye, ViewRight(view)), view), {1.0f, 0.0f, 0.0f},
             "right is view-space +x");
}

const Vec3 kGlassQuad[] = {
    {-1.15f, 1.8f, 0.455f}, {-0.85f, 1.8f, 0.545f}, {-0.85f, 2.2f, 0.545f}, {-1.15f, 2.2f, 0.455f},
};

void InverseTests() {
    std::printf("Inverse\n");
    const Mat4 view = LookAtLH(kEye, {-1.0f, 2.0f, 0.6f}, {0.0f, 1.0f, 0.0f});
    const Mat4 proj = PerspectiveLH(std::tan(25.0f * 3.14159265f / 180.0f), 16.0f / 9.0f, 0.5f, 1024.0f);
    for (const Mat4* m : {&view, &proj}) {
        const Mat4 i = Multiply(*m, Inverse(*m));
        bool identity = true;
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                identity = identity && std::fabs(i.m[r][c] - (r == c ? 1.0f : 0.0f)) < 1e-4f;
            }
        }
        Check(identity, "a matrix times its inverse is the identity");
    }
}

void MirrorCameraTests() {
    std::printf("MakeMirrorCamera\n");
    const Plane glass = PlaneFromPointNormal(kGlass, kGlassFacing);
    bool on_glass = true;
    for (const Vec3& v : kGlassQuad) on_glass = on_glass && std::fabs(SignedDistance(glass, v)) < 1e-3f;
    Check(on_glass, "the test glass lies in its plane");

    const MirrorCamera cam = MakeMirrorCamera(kEye, glass, kGlassQuad, 4, 1.05f);
    Check(Determinant3(cam.view) > 0.0f, "the view handed to the engine is a proper rotation");
    CheckVec(ViewEye(cam.view), TransformPoint(kEye, ReflectionMatrix(glass)),
             "its eye is the eye reflected in the glass");

    const Mat4 vp = Multiply(cam.view, PerspectiveLH(cam.tan_half_y, cam.aspect, cam.near_clip, 1024.0f));
    bool inside = true;
    float widest_x = 0.0f, widest_y = 0.0f;
    for (const Vec3& v : kGlassQuad) {
        const Clip c = ToClip(v, vp);
        inside = inside && c.w > 0.0f && std::fabs(c.x) < c.w && std::fabs(c.y) < c.w && c.z > 0.0f;
        widest_x = std::fmax(widest_x, std::fabs(c.x / c.w));
        widest_y = std::fmax(widest_y, std::fabs(c.y / c.w));
    }
    Check(inside, "every glass vertex is inside the frustum, beyond the near plane");
    Check(widest_x > 0.9f && widest_y > 0.9f, "and the frustum is no wider than the glass needs");

    // What the eye sees at a point of the glass is the world point whose
    // reflection lies on the line from the eye through it. The mirror camera
    // draws that world point where the glass point projects.
    const Vec3 p = {-1.0f, 2.1f, 0.5f};
    const Vec3 seen = Add(kEye, Scale(Sub(p, kEye), 6.0f));
    const Vec3 world = TransformPoint(seen, ReflectionMatrix(glass));
    const Clip at_glass = ToClip(p, vp);
    const Clip at_world = ToClip(world, vp);
    CheckClose(at_world.x / at_world.w, at_glass.x / at_glass.w,
               "the reflected world point lands where the glass point does: x");
    CheckClose(at_world.y / at_world.w, at_glass.y / at_glass.w, "y");
    Check(SignedDistance(glass, world) > 0.0f, "and it is on the glass's reflective side");
}

void SmoothDirectionTests() {
    std::printf("SmoothDirection\n");
    const float deg = 3.14159265f / 180.0f;
    const float tau = 0.5f;
    auto turned = [&](float yaw_deg) {
        return Vec3{std::sin(yaw_deg * deg), 0.0f, std::cos(yaw_deg * deg)};
    };
    auto yaw_of = [&](Vec3 v) { return std::atan2(v.x, v.z) / deg; };

    // A mirror bouncing on its hinge: 1.4 degrees either way at 3 Hz, at 60
    // frames a second.
    Vec3 held = turned(0.0f);
    float lo = 0.0f, hi = 0.0f;
    for (int f = 0; f < 600; ++f) {
        const float t = f / 60.0f;
        held = SmoothDirection(held, turned(1.4f * std::sin(2.0f * 3.14159265f * 3.0f * t)), 1.0f / 60.0f, tau);
        if (f > 120) {
            lo = std::fmin(lo, yaw_of(held));
            hi = std::fmax(hi, yaw_of(held));
        }
    }
    Check(hi - lo < 0.3f, "a 2.8 degree swing at 3 Hz is held to under 0.3 degrees");
    if (hi - lo >= 0.3f) std::printf("        held range %.4f degrees\n", hi - lo);

    // A mirror knocked to a new angle is followed, at any frame rate.
    for (int rate : {30, 60, 144}) {
        held = turned(0.0f);
        for (int f = 0; f < rate * 3; ++f) held = SmoothDirection(held, turned(5.0f), 1.0f / rate, tau);
        Check(std::fabs(yaw_of(held) - 5.0f) < 0.05f, "a 5 degree knock is followed within 3 seconds");
    }
    float at30 = 0.0f, at144 = 0.0f;
    held = turned(0.0f);
    for (int f = 0; f < 15; ++f) held = SmoothDirection(held, turned(5.0f), 1.0f / 30.0f, tau);
    at30 = yaw_of(held);
    held = turned(0.0f);
    for (int f = 0; f < 72; ++f) held = SmoothDirection(held, turned(5.0f), 1.0f / 144.0f, tau);
    at144 = yaw_of(held);
    Check(std::fabs(at30 - at144) < 0.02f, "half a second of filtering does the same at 30 and 144 Hz");
    CheckClose(Length(held), 1.0f, "the held facing stays a unit vector");
}

}  // namespace

int main() {
    std::printf("MudRunner head tracking - mirror camera tests\n");
    std::printf("=====================================================\n");
    saber_test::Run("ReflectionTests", [] { ReflectionTests(); });
    saber_test::Run("ViewAxesTests", [] { ViewAxesTests(); });
    saber_test::Run("MirrorCameraTests", [] { MirrorCameraTests(); });
    saber_test::Run("InverseTests", [] { InverseTests(); });
    saber_test::Run("SmoothDirectionTests", [] { SmoothDirectionTests(); });
    return saber_test::Summary("mirror camera");
}
