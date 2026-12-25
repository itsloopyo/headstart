// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>

#include <cameraunlock/camera/fov_axis.h>

#include "check.h"
#include "unity_math.h"
#include "vector3.h"

namespace {

using namespace uht::unity;
using uht::test::Near;

constexpr float kHalfRad = 3.14159265f / 360.f;

Quaternion AngleAxis(float deg, Vector3 axis) {
    const float s = std::sin(deg * kHalfRad);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(deg * kHalfRad)};
}

void Frames() {
    // Unity turns right about +Y and looks down about +X; the shared frame calls
    // both positive yaw and negative pitch.
    const uht::Rot yaw = ToShared(AngleAxis(30, {0, 1, 0}));
    CHECK(Near(yaw.yaw, 30, 1e-4) && Near(yaw.pitch, 0, 1e-4) && Near(yaw.roll, 0, 1e-4));
    const uht::Rot down = ToShared(AngleAxis(20, {1, 0, 0}));
    CHECK(Near(down.pitch, -20, 1e-4) && Near(down.yaw, 0, 1e-4));
    const uht::Vec3 p = ToShared(Vector3{1, 2, 3});
    CHECK(Near(p.x, 300) && Near(p.y, 100) && Near(p.z, 200));
    const Vector3 back = FromShared(p);
    CHECK(Near(back.x, 1, 1e-6) && Near(back.y, 2, 1e-6) && Near(back.z, 3, 1e-6));
    // A round trip through the shared angles keeps the rotation.
    const Quaternion q = Mul(AngleAxis(40, {0, 1, 0}), Mul(AngleAxis(-15, {1, 0, 0}), AngleAxis(10, {0, 0, 1})));
    const Quaternion r = FromShared(ToShared(q));
    const float dot = std::fabs(q.x * r.x + q.y * r.y + q.z * r.z + q.w * r.w);
    CHECK(Near(dot, 1, 1e-5));
}

void Matrices() {
    const Vector3 pos{1, 2, 3};
    const Quaternion rot = AngleAxis(90, {0, 1, 0});
    // A camera turned right looks down world +X; a point ahead of it sits at view -Z.
    const Matrix4x4 view = WorldToCamera(pos, rot);
    const Vector3 ahead = MultiplyPoint(view, {6, 2, 3});
    CHECK(Near(ahead.x, 0, 1e-5) && Near(ahead.y, 0, 1e-5) && Near(ahead.z, -5, 1e-5));
    // The view a moved camera renders with is the clean view times clean * moved^-1.
    const Matrix4x4 clean = Trs(pos, rot), moved = Trs({1.1f, 2.f, 3.2f}, Mul(AngleAxis(10, {0, 1, 0}), rot));
    const Matrix4x4 composed = Mul(WorldToCamera(pos, rot), Mul(clean, RigidInverse(moved)));
    const Matrix4x4 direct = WorldToCamera({1.1f, 2.f, 3.2f}, Mul(AngleAxis(10, {0, 1, 0}), rot));
    bool same = true;
    for (int i = 0; i < 16; ++i) same = same && Near(composed.m[i], direct.m[i], 1e-5);
    CHECK(same);
}

void Turns() {
    // A carried light leads the head: 20 degrees right at 1.5x is 30 right, about the same axis.
    const Quaternion led = ScaleTurn(AngleAxis(20, {0, 1, 0}), 1.5f);
    const Quaternion want = AngleAxis(30, {0, 1, 0});
    CHECK(Near(led.x, want.x, 1e-5) && Near(led.y, want.y, 1e-5) && Near(led.z, want.z, 1e-5) && Near(led.w, want.w, 1e-5));
    // The same turn written in the other hemisphere scales the short way, not to 177 degrees.
    const Quaternion flipped = ScaleTurn({-want.x, -want.y, -want.z, -want.w}, 0.5f);
    const Quaternion half = AngleAxis(15, {0, 1, 0});
    CHECK(Near(flipped.y, half.y, 1e-5) && Near(flipped.w, half.w, 1e-5));
    const Quaternion none = ScaleTurn({0, 0, 0, 1}, 1.5f);
    CHECK(Near(none.w, 1, 1e-6));
    // A body faces its yaw whatever its pitch; lying face down, the way its top points.
    CHECK(Near(FacingYaw(Mul(AngleAxis(-70, {0, 1, 0}), AngleAxis(30, {1, 0, 0}))), -70, 1e-3));
    CHECK(Near(FacingYaw(Mul(AngleAxis(45, {0, 1, 0}), AngleAxis(90, {1, 0, 0}))), 45, 1e-3));
    const Quaternion y = Yaw(30);
    CHECK(Near(y.y, want.y, 1e-6) && Near(y.w, want.w, 1e-6));
}

bool SameTurn(const Quaternion& a, const Quaternion& b) {
    return Near(std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w), 1, 1e-6);
}

void LocalPoses() {
    const Vector3 camera{10, 2, -4};
    const Quaternion facing = Mul(AngleAxis(70, {0, 1, 0}), AngleAxis(-12, {1, 0, 0}));
    // The head 25 degrees right and 3 down, the eye 6 cm right and 2 forward of the camera.
    const Quaternion head = Mul(AngleAxis(25, {0, 1, 0}), AngleAxis(3, {1, 0, 0}));
    const Quaternion tracked = Mul(facing, head);
    const Vector3 lean = Rotate(facing, {0.06f, 0, 0.02f});
    const Vector3 eye{camera.x + lean.x, camera.y + lean.y, camera.z + lean.z};
    const LocalPose local = ToLocal(camera, facing, eye, tracked);

    // On the camera it was worked out for, it is the pose itself.
    Vector3 put;
    Quaternion turned;
    FromLocal(local, camera, facing, put, turned);
    CHECK(Near(put.x, eye.x, 1e-5) && Near(put.y, eye.y, 1e-5) && Near(put.z, eye.z, 1e-5));
    CHECK(SameTurn(turned, tracked));

    // The game then moves the camera 0.85 m and turns it 2 degrees before a [[scope]] runs:
    // the view takes the head's turn and lean from where the camera is now. The pose held as a
    // move in the world swings the carry through the head's turn and puts the eye 37 cm off.
    const Vector3 carried{camera.x + 0.8f, camera.y, camera.z - 0.3f};
    const Quaternion now = Mul(AngleAxis(2, {0, 1, 0}), facing);
    FromLocal(local, carried, now, put, turned);
    const Vector3 want = Rotate(now, {0.06f, 0, 0.02f});
    CHECK(Near(put.x, carried.x + want.x, 1e-5) && Near(put.y, carried.y + want.y, 1e-5) && Near(put.z, carried.z + want.z, 1e-5));
    CHECK(SameTurn(turned, Mul(now, head)));
    const Vector3 world = MultiplyPoint(Mul(Trs(eye, tracked), RigidInverse(Trs(camera, facing))), carried);
    const float dx = world.x - put.x, dy = world.y - put.y, dz = world.z - put.z;
    CHECK(std::sqrt(dx * dx + dy * dy + dz * dz) > 0.3f);

    // Taking it off gives back the camera it went on.
    Vector3 back;
    Quaternion backTurn;
    BackFromLocal(local, put, turned, back, backTurn);
    CHECK(Near(back.x, carried.x, 1e-5) && Near(back.y, carried.y, 1e-5) && Near(back.z, carried.z, 1e-5));
    CHECK(SameTurn(backTurn, now));
}

// Where a world direction lands in NDC through a view and a projection's m00 and m11.
bool Lands(const Matrix4x4& view, const Vector3& dir, float m00, float m11, float& x, float& y) {
    const Vector3 v{view.At(0, 0) * dir.x + view.At(0, 1) * dir.y + view.At(0, 2) * dir.z,
                    view.At(1, 0) * dir.x + view.At(1, 1) * dir.y + view.At(1, 2) * dir.z,
                    view.At(2, 0) * dir.x + view.At(2, 1) * dir.y + view.At(2, 2) * dir.z};
    if (!(v.z < 0)) return false;
    x = m00 * v.x / -v.z;
    y = m11 * v.y / -v.z;
    return true;
}

// The second eye's place, for a camera whose view stands apart from its transform.
void ViewsFromFurtherAlong() {
    const Vector3 eye{120.5f, 3.f, -40.f}, by{0.06f, 0.f, -0.02f};
    const Quaternion clean = AngleAxis(-37, {0, 1, 0});
    const Matrix4x4 plain = WorldToCamera(eye, clean), along = WorldToCamera(Sum(eye, by), clean);
    const Matrix4x4 from = ViewFrom(plain, by);
    bool same = true;
    for (int i = 0; i < 16; ++i) same = same && Near(from.m[i], along.m[i], 1e-4);
    CHECK(same);
    // Turned as the held item's is, the eye still goes the whole way.
    const Matrix4x4 turned = WeaponView(plain, Rotate(AngleAxis(-20, {0, 1, 0}), {0, 0, 1}), 0.8f, 0.8f);
    const Vector3 seen = MultiplyPoint(ViewFrom(turned, by), Sum(eye, by));
    CHECK(std::fabs(seen.x) < 1e-4f && std::fabs(seen.y) < 1e-4f && std::fabs(seen.z) < 1e-4f);

    CHECK(ViewStands(turned, turned, by));
    CHECK(!ViewStands(plain, along, by));
    // A camera that is not moved is left without a matrix of ours.
    CHECK(!ViewStands(plain, plain, {0, 0, 0}));
}

void WeaponViews() {
    // The world at 46.6 degrees vertical (Jump Space's 59.2 with the sights up, at GameFov 65
    // for its 80), a weapon at 40, both 16:9. The head 18 right, 6 down, 4 rolled.
    const float aspect = 16.f / 9.f;
    const float worldM11 = 1 / std::tan(46.6f * kHalfRad), weaponM11 = 1 / std::tan(40.f * kHalfRad);
    const float worldM00 = worldM11 / aspect, weaponM00 = weaponM11 / aspect;
    const Vector3 eye{3, 1.6f, -7};
    const Quaternion clean = Mul(AngleAxis(130, {0, 1, 0}), AngleAxis(-10, {1, 0, 0}));
    const Quaternion head = Mul(AngleAxis(18, {0, 1, 0}), Mul(AngleAxis(6, {1, 0, 0}), AngleAxis(4, {0, 0, 1})));
    const Matrix4x4 drawn = WorldToCamera(eye, Mul(clean, head));
    const Vector3 aim = Rotate(clean, {0, 0, 1});
    const Matrix4x4 weapon = WeaponView(drawn, aim, worldM00 / weaponM00, worldM11 / weaponM11);

    // The aim lands on the weapon where the world puts it; drawn through the world's view,
    // the weapon's narrower projection would have it further out.
    float wx = 0, wy = 0, gx = 0, gy = 0, ux = 0, uy = 0;
    CHECK(Lands(drawn, aim, worldM00, worldM11, wx, wy));
    CHECK(Lands(weapon, aim, weaponM00, weaponM11, gx, gy));
    CHECK(Near(gx, wx, 1e-5) && Near(gy, wy, 1e-5));
    CHECK(Lands(drawn, aim, weaponM00, weaponM11, ux, uy) && std::fabs(ux - wx) > 0.02f);

    // A turn, not a stretch: the axes stay unit and square, and the eye stays put.
    for (int r = 0; r < 3; ++r)
        for (int s = 0; s < 3; ++s) {
            const float dot = weapon.At(r, 0) * weapon.At(s, 0) + weapon.At(r, 1) * weapon.At(s, 1) + weapon.At(r, 2) * weapon.At(s, 2);
            CHECK(Near(dot, r == s ? 1.f : 0.f, 1e-5));
        }
    const Vector3 at = MultiplyPoint(weapon, eye);
    CHECK(Near(at.x, 0, 1e-4) && Near(at.y, 0, 1e-4) && Near(at.z, 0, 1e-4));

    // The same projections, or the head straight ahead, leave the drawn view.
    const Matrix4x4 same = WeaponView(drawn, aim, 1, 1);
    const Matrix4x4 ahead = WeaponView(WorldToCamera(eye, clean), aim, worldM00 / weaponM00, worldM11 / weaponM11);
    const Matrix4x4 straight = WorldToCamera(eye, clean);
    bool kept = true;
    for (int i = 0; i < 16; ++i) kept = kept && Near(same.m[i], drawn.m[i], 1e-5) && Near(ahead.m[i], straight.m[i], 1e-5);
    CHECK(kept);

    // An aim behind the eye is not turned onto.
    const Matrix4x4 behind = WeaponView(drawn, {-aim.x, -aim.y, -aim.z}, 0.9f, 0.9f);
    bool untouched = true;
    for (int i = 0; i < 16; ++i) untouched = untouched && behind.m[i] == drawn.m[i];
    CHECK(untouched);
}

}  // namespace

void Pointer() {
    float x = 0, y = 0;
    CHECK(PointerPixels(true, 0, 0, {0, 0, 1}, 0, 0, 1600, 900, 24, x, y) && Near(x, 800) && Near(y, 450));
    // Pixels from the bottom left: NDC y up is up the screen.
    CHECK(PointerPixels(true, -0.5f, 0.5f, {0, 0, 1}, 0, 0, 1600, 900, 24, x, y) && Near(x, 400) && Near(y, 675));
    CHECK(PointerPixels(true, 3, -3, {0, 0, 1}, 0, 0, 1600, 900, 24, x, y) && Near(x, 1576) && Near(y, 24));
    // Behind the eye: at the edge on the side the aim points.
    CHECK(PointerPixels(false, 0, 0, {-0.2f, 0.1f, -1}, 0, 0, 1600, 900, 24, x, y) && Near(x, 24) && Near(y, 876));
    CHECK(!PointerPixels(true, 0, 0, {0, 0, 1}, 0, 0, 40, 900, 24, x, y));
}

void CanvasOffsets() {
    // A parent at the canvas's own scale takes the canvas's units.
    float x = 100, y = -50;
    CHECK(CanvasOffsetInParent({2, 2, 1}, {2, 2, 1}, x, y) && Near(x, 100) && Near(y, -50));
    // A HUD panel at half scale under a canvas at scale factor 2: its children move twice as far in its units.
    x = 100, y = -50;
    CHECK(CanvasOffsetInParent({2, 2, 1}, {1, 1, 0.5f}, x, y) && Near(x, 200) && Near(y, -100));
    // Across and up scale apart.
    x = 10, y = 10;
    CHECK(CanvasOffsetInParent({1, 1, 1}, {0.5f, 4, 1}, x, y) && Near(x, 20) && Near(y, 2.5f));
    x = 10, y = 10;
    CHECK(!CanvasOffsetInParent({1, 1, 1}, {0, 1, 1}, x, y));
}

// Unity's conventions for the world-space canvas tests below: clip z -1 to 1, the camera looking
// down +z in the world and -z in view space.
Matrix4x4 FromRows(const float (&r)[16]) {
    Matrix4x4 m{};
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column) m.At(row, column) = r[row * 4 + column];
    return m;
}

Matrix4x4 Perspective(float fovY, float aspect, float nearPlane, float farPlane) {
    const float f = 1.f / std::tan(fovY * kHalfRad);
    return FromRows({f / aspect, 0, 0, 0, 0, f, 0, 0, 0, 0, (farPlane + nearPlane) / (nearPlane - farPlane),
                     2.f * farPlane * nearPlane / (nearPlane - farPlane), 0, 0, -1, 0});
}

bool Shown(const Matrix4x4& viewProjection, const Vector3& p, float& x, float& y) {
    float clip[4];
    for (int r = 0; r < 4; ++r)
        clip[r] = viewProjection.At(r, 0) * p.x + viewProjection.At(r, 1) * p.y + viewProjection.At(r, 2) * p.z + viewProjection.At(r, 3);
    if (!(clip[3] > 0)) return false;
    x = clip[0] / clip[3];
    y = clip[1] / clip[3];
    return true;
}

// Viewfinder: a held thing drawn at 60 degrees from a view fixed at the origin, over a world at 75.
void HeldProjections() {
    const Matrix4x4 fixed = WorldToCamera({0, 0, 0}, {0, 0, 0, 1});
    const Vector3 position{3, 1.6f, -7};
    const Quaternion rotation = Mul(AngleAxis(130, {0, 1, 0}), AngleAxis(-10, {1, 0, 0}));
    for (const float aspect : {16.f / 9.f, 32.f / 9.f}) {
        const Matrix4x4 own = Perspective(60, aspect, 0.05f, 500), world = Perspective(75, aspect, 0.05f, 500);
        const float widen = std::tan(75 * kHalfRad) / std::tan(60 * kHalfRad);
        const Vector3 held[] = {{0.2f, -0.15f, 0.5f}, {-0.1f, -0.05f, 0.7f}, {0, 0, 1}};
        // The head straight leaves the game's own picture.
        const Matrix4x4 straight = HeldProjection(own, world, LocalPose{});
        for (int i = 0; i < 16; ++i) CHECK(Near(straight.m[i], own.m[i], 1e-4));

        // Turned 25 right, 8 down, 5 rolled and leaned: each point lands where the world's drawn
        // view puts a point of the world that the clean view showed in the same place.
        const Quaternion head = Mul(AngleAxis(25, {0, 1, 0}), Mul(AngleAxis(8, {1, 0, 0}), AngleAxis(5, {0, 0, 1})));
        const Vector3 lean = Rotate(rotation, {0.06f, 0.03f, 0.04f});
        const Vector3 eye{position.x + lean.x, position.y + lean.y, position.z + lean.z};
        const Quaternion tracked = Mul(rotation, head);
        const Matrix4x4 drawn = Mul(HeldProjection(own, world, ToLocal(position, rotation, eye, tracked)), fixed);
        const Matrix4x4 cleanWorld = Mul(world, WorldToCamera(position, rotation)), drawnWorld = Mul(world, WorldToCamera(eye, tracked));
        for (const Vector3& p : held) {
            const Vector3 in = Rotate(rotation, {p.x * widen, p.y * widen, p.z});
            const Vector3 at{position.x + in.x, position.y + in.y, position.z + in.z};
            float hx = 0, hy = 0, wx = 0, wy = 0;
            CHECK(Shown(Mul(own, fixed), p, hx, hy) && Shown(cleanWorld, at, wx, wy) && Near(hx, wx, 1e-4) && Near(hy, wy, 1e-4));
            CHECK(Shown(drawn, p, hx, hy) && Shown(drawnWorld, at, wx, wy) && Near(hx, wx, 1e-3) && Near(hy, wy, 1e-3));
        }

        // The second eye in 3D is to the right of that one, and the world's camera goes there along its own right.
        const Vector3 along = Rotate(tracked, {0.03f, 0, 0});
        const LocalPose right = ToTheRight(ToLocal(position, rotation, eye, tracked), 0.03f);
        const Matrix4x4 second = Mul(HeldProjection(own, world, right), fixed), secondWorld = Mul(world, ViewFrom(WorldToCamera(eye, tracked), along));
        // An eye in a headset has a lens of its own that does not look at the middle of its picture, and sees a held
        // thing at its place in the world.
        Matrix4x4 lens = Perspective(96, 0.93f, 0.05f, 1000);
        lens.At(0, 2) = -0.17f;
        lens.At(1, 2) = 0.08f;
        const Matrix4x4 inside = Mul(HeldFromEye(own, lens, right), fixed);
        const Matrix4x4 insideWorld = Mul(lens, WorldToCamera({eye.x + along.x, eye.y + along.y, eye.z + along.z}, tracked));
        for (const Vector3& p : held) {
            const Vector3 wide = Rotate(rotation, {p.x * widen, p.y * widen, p.z}), in = Rotate(rotation, p);
            float hx = 0, hy = 0, wx = 0, wy = 0;
            CHECK(Shown(second, p, hx, hy) && Shown(secondWorld, {position.x + wide.x, position.y + wide.y, position.z + wide.z}, wx, wy));
            CHECK(Near(hx, wx, 1e-3) && Near(hy, wy, 1e-3));
            CHECK(Shown(inside, p, hx, hy) && Shown(insideWorld, {position.x + in.x, position.y + in.y, position.z + in.z}, wx, wy));
            CHECK(Near(hx, wx, 1e-3) && Near(hy, wy, 1e-3));
        }
        // How near and far the pass itself draws stays its own.
        const Matrix4x4 ahead = HeldFromEye(own, lens, LocalPose{});
        for (int c = 0; c < 4; ++c) CHECK(Near(ahead.At(2, c), own.At(2, c), 1e-4) && Near(ahead.At(3, c), own.At(3, c), 1e-4));
    }
}

Matrix4x4 Ortho(float aspect, float halfHeight, float nearPlane, float farPlane) {
    return FromRows({1.f / (halfHeight * aspect), 0, 0, 0, 0, 1.f / halfHeight, 0, 0, 0, 0, -2.f / (farPlane - nearPlane),
                     -(farPlane + nearPlane) / (farPlane - nearPlane), 0, 0, 0, 1});
}

// A camera at `position` turned right by yaw and up by pitch.
Quaternion Facing(float yaw, float pitch) { return Mul(AngleAxis(yaw, {0, 1, 0}), AngleAxis(-pitch, {1, 0, 0})); }

Matrix4x4 ViewOf(float yaw, float pitch, Vector3 position = {0, 0, 0}) { return WorldToCamera(position, Facing(yaw, pitch)); }

// NDC x and y; the point must be in front of the camera.
void ToNdc(const Matrix4x4& vp, const Vector3& p, float& x, float& y) {
    float clip[4];
    for (int r = 0; r < 4; ++r) clip[r] = vp.At(r, 0) * p.x + vp.At(r, 1) * p.y + vp.At(r, 2) * p.z + vp.At(r, 3);
    CHECK(clip[3] > 0);
    x = clip[0] / clip[3];
    y = clip[1] / clip[3];
}

Vector3 Hit(const Matrix4x4& vp, float x, float y, const Vector3& point, const Vector3& normal) {
    Vector3 hit{};
    CHECK(PointOnPlane(vp, x, y, point, normal, hit));
    return hit;
}

void WorldCanvases() {
    for (const float aspect : {16.f / 9.f, 21.f / 9.f, 32.f / 9.f}) {
        // A HUD camera drawing a canvas that fills its view (orthographic, half height 1, the canvas
        // 5 m out facing it): the move from the view's centre to an aim point is the NDC point times
        // half the canvas.
        const Matrix4x4 hud = Mul(Ortho(aspect, 1, 0.3f, 100), ViewOf(0, 0));
        const Vector3 centre = Hit(hud, 0, 0, {0, 0, 5}, {0, 0, 1});
        const Vector3 aim = Hit(hud, 0.5f, -0.25f, {0, 0, 5}, {0, 0, 1});
        CHECK(Near(aim.x - centre.x, 0.5f * aspect, 1e-4) && Near(aim.y - centre.y, -0.25f, 1e-4) && Near(aim.z, 5, 1e-4));
    }

    // The player's camera turned by the head draws the clean aim's point (8 m straight ahead) at
    // some NDC point. The game lays its crosshair out at the HUD view's centre plus a move of its
    // own (gameX, gameY on the canvas). Moved by what the HUD camera shows between its centre and
    // that NDC point, the crosshair is drawn there, carrying the game's own move with it: no drift
    // and no overcompensation at any aspect.
    struct Case {
        float aspect, yaw, pitch, gameX, gameY;
    };
    for (const Case& c : {Case{16.f / 9.f, 25, 0, 0, 0}, Case{16.f / 9.f, -25, 0, 0, 0}, Case{16.f / 9.f, 0, 15, 0, 0},
                          Case{21.f / 9.f, 25, 15, 0, 0}, Case{21.f / 9.f, -25, -15, 0, 0}, Case{32.f / 9.f, -25, 15, 0, 0},
                          Case{32.f / 9.f, 25, -15, 0, 0}, Case{16.f / 9.f, 25, 0, 0.3f, -0.1f}, Case{32.f / 9.f, -25, 15, -0.2f, 0.15f}}) {
        const Matrix4x4 tracked = Mul(Perspective(60, c.aspect, 0.1f, 500), ViewOf(c.yaw, c.pitch));
        float aimX = 0, aimY = 0;
        ToNdc(tracked, {0, 0, 8}, aimX, aimY);
        const Matrix4x4 hud = Mul(Ortho(c.aspect, 1, 0.3f, 100), ViewOf(0, 0));
        const Vector3 from = Hit(hud, 0, 0, {0, 0, 5}, {0, 0, 1});
        const Vector3 to = Hit(hud, aimX, aimY, {0, 0, 5}, {0, 0, 1});
        float drawnX = 0, drawnY = 0, ownX = 0, ownY = 0;
        ToNdc(hud, {c.gameX + to.x - from.x, c.gameY + to.y - from.y, 5}, drawnX, drawnY);
        ToNdc(hud, {c.gameX, c.gameY, 5}, ownX, ownY);
        CHECK(Near(drawnX, aimX + ownX, 1e-4) && Near(drawnY, aimY + ownY, 1e-4));
    }

    {
        // A world-space canvas 2 m ahead of the clean eye, drawn by the player's camera turned 25
        // degrees and leaned 10 cm right by the head: the crosshair goes where the line from the
        // tracked eye to the aim point (10 m ahead) crosses the canvas, so it covers that point.
        const Matrix4x4 tracked = Mul(Perspective(70, 16.f / 9.f, 0.1f, 500), ViewOf(25, 0, {0.1f, 0, 0}));
        float x = 0, y = 0;
        ToNdc(tracked, {0, 0, 10}, x, y);
        const Vector3 onCanvas = Hit(tracked, x, y, {0, 0, 2}, {0, 0, 1});
        CHECK(Near(onCanvas.z, 2, 1e-4) && Near(onCanvas.x, 0.08f, 1e-4) && Near(onCanvas.y, 0, 1e-4));
    }

    {
        // Near 1 cm and far 10 km, the camera 1 km from the origin, turned 30 and pitched -10: the
        // point a canvas half a metre out shows at an NDC point is the one drawn there.
        const Vector3 eye{1000, 0, 0};
        const Quaternion facing = Facing(30, -10);
        const Matrix4x4 vp = Mul(Perspective(60, 16.f / 9.f, 0.01f, 10000), WorldToCamera(eye, facing));
        const Vector3 target = Sum(eye, Rotate(facing, {0.1f, -0.05f, 0.5f}));
        float x = 0, y = 0;
        ToNdc(vp, target, x, y);
        const Vector3 hit = Hit(vp, x, y, target, Rotate(facing, {0, 0, 1}));
        CHECK(Near(hit.x, target.x, 1e-3) && Near(hit.y, target.y, 1e-3) && Near(hit.z, target.z, 1e-3));
    }

    {
        // A world-space canvas 1.5 m ahead of the game's camera, drawn by the player's camera
        // itself, the game's crosshair at the centre of its view. The head turns and leans the
        // drawn view; the aim is the clean view's centre 12 m out. Moved by CanvasMove, the
        // crosshair is drawn exactly on the aim at every aspect: no drift, no overcompensation.
        struct Turn {
            float yaw, pitch;
            Vector3 lean;
        };
        for (const float aspect : {16.f / 9.f, 21.f / 9.f, 32.f / 9.f})
            for (const Turn& t : {Turn{25, 0, {0, 0, 0}}, Turn{-25, 0, {0, 0, 0}}, Turn{0, 15, {0, 0, 0}}, Turn{0, -15, {0, 0, 0}},
                                  Turn{20, 10, {0.1f, 0.03f, 0}}, Turn{-30, -12, {-0.12f, 0, 0.05f}}}) {
                const Vector3 camera{3, 1.7f, -2};
                const Quaternion facing = Facing(40, -5);
                const Matrix4x4 projection = Perspective(70, aspect, 0.05f, 1000);
                const Matrix4x4 laidOut = Mul(projection, WorldToCamera(camera, facing));
                const Vector3 eye = Sum(camera, Rotate(facing, t.lean));
                const Matrix4x4 drawn = Mul(projection, WorldToCamera(eye, Mul(facing, Facing(t.yaw, t.pitch))));
                const Vector3 forward = Rotate(facing, {0, 0, 1});
                float aimX = 0, aimY = 0;
                ToNdc(drawn, Along(camera, forward, 12), aimX, aimY);
                const Vector3 canvas = Along(camera, forward, 1.5f);
                Vector3 from{}, to{};
                CHECK(CanvasMove(laidOut, drawn, aimX, aimY, canvas, forward, from, to));
                // The game's crosshair sits where the laid-out view's centre meets the canvas.
                CHECK(Near(from.x, canvas.x, 1e-4) && Near(from.y, canvas.y, 1e-4) && Near(from.z, canvas.z, 1e-4));
                float x = 0, y = 0;
                ToNdc(drawn, Sum(canvas, Difference(to, from)), x, y);
                CHECK(Near(x, aimX, 1e-4) && Near(y, aimY, 1e-4));
                // Moved the other way round (the views swapped), it would miss the aim.
                Vector3 wrongFrom{}, wrongTo{};
                CHECK(CanvasMove(drawn, laidOut, aimX, aimY, canvas, forward, wrongFrom, wrongTo));
                ToNdc(drawn, Sum(canvas, Difference(wrongTo, wrongFrom)), x, y);
                CHECK(!(Near(x, aimX, 1e-3) && Near(y, aimY, 1e-3)));
            }
    }

    const Matrix4x4 vp = Mul(Perspective(60, 16.f / 9.f, 0.1f, 500), ViewOf(0, 0));
    Vector3 hit{};
    // Seen edge on.
    CHECK(!PointOnPlane(vp, 0, 0, {1, 0, 5}, {1, 0, 0}, hit));
    // Nearly edge on: the line of sight meets the plane's normal at a cosine of 5e-4, under the 1e-3 floor.
    CHECK(!PointOnPlane(vp, 0, 0, {0, 0, 5}, {1, 0, 5e-4f}, hit));
    CHECK(PointOnPlane(vp, 0, 0, {0, 0, 5}, {1, 0, 2e-3f}, hit));
    // Behind the camera.
    CHECK(!PointOnPlane(vp, 0, 0, {0, 0, -5}, {0, 0, 1}, hit));
    // A matrix with no inverse.
    CHECK(!PointOnPlane(Matrix4x4{}, 0, 0, {0, 0, 5}, {0, 0, 1}, hit));
}

// Hor+ on a 1440 pixel high 16:9, 21:9 and 32:9 screen at a vertical FOV of 60: the view widens to
// 91.5, 108.1 and 128.1 degrees (what the widescreen log line says), and a direction 25 degrees
// right and 10 up, put through the projection Unity builds at each aspect and placed by
// PointerPixels, lands where a pinhole camera of that height puts it: the same pixels from the
// middle at every aspect.
void Widescreens() {
    const struct {
        int width;
        double horizontal;
    } screens[] = {{2560, 91.4928}, {3440, 108.1124}, {5120, 128.0549}};
    constexpr float kHeight = 1440, kVertical = 60, kMargin = 24;
    const float yaw = 50 * kHalfRad, pitch = 20 * kHalfRad;
    const Vector3 aim{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    const float focal = kHeight / 2 / std::tan(kVertical * kHalfRad);
    const float wantX = focal * aim.x / aim.z, wantY = focal * aim.y / aim.z;
    CHECK(Near(wantX, 581.52f, 0.01f) && Near(wantY, 242.63f, 0.01f));
    for (const auto& screen : screens) {
        const float width = static_cast<float>(screen.width);
        using cameraunlock::camera::FovAxis;
        const double horizontal = cameraunlock::camera::fov::FromVertical(kVertical, FovAxis::Horizontal, width / kHeight);
        CHECK(Near(static_cast<float>(horizontal), static_cast<float>(screen.horizontal), 1e-3f));
        const Matrix4x4 projection = Mul(Perspective(kVertical, width / kHeight, 0.1f, 1000.f), ViewOf(0, 0));
        float ndcX = 0, ndcY = 0, x = 0, y = 0;
        ToNdc(projection, aim, ndcX, ndcY);
        CHECK(PointerPixels(true, ndcX, ndcY, aim, 0, 0, width, kHeight, kMargin, x, y));
        CHECK(Near(x - width / 2, wantX, 0.05f) && Near(y - kHeight / 2, wantY, 0.05f));
        // Half the horizontal FOV to the right is the right edge of the drawn view.
        const float edge = static_cast<float>(horizontal) * kHalfRad;
        ToNdc(projection, {std::sin(edge), 0, std::cos(edge)}, ndcX, ndcY);
        CHECK(Near(ndcX, 1, 1e-4f) && Near(ndcY, 0, 1e-5f));
    }
}

// A game that holds its picture to 16:9 may draw its camera to the middle of a wider screen (Blue
// Prince's FirstPersonCharacter draws 2560x1440 of 5120x1440, with the game's bars over the sides)
// or to a band across a taller one, while the pointer it draws is in screen pixels. So the pointer
// is the camera's NDC placed in that part of the screen: on the screen's middle when the aim is
// straight ahead, and kept inside the picture, never over the bars.
void PointerInPartOfScreen() {
    const struct {
        float screenW, screenH, left, bottom;
    } screens[] = {
        {2560, 1440, 0, 0},     // 16:9, the camera draws all of it
        {3440, 1440, 440, 0},   // 21:9, a 2560x1440 picture in the middle
        {5120, 1440, 1280, 0},  // 32:9, the same
        {2560, 1600, 0, 80},    // 16:10, a 2560x1440 band in the middle
    };
    constexpr float kW = 2560, kH = 1440, kVertical = 68, kMargin = 24;
    const float yaw = 50 * kHalfRad, pitch = 20 * kHalfRad;
    const Vector3 aim{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    const float focal = kH / 2 / std::tan(kVertical * kHalfRad);
    const Matrix4x4 projection = Mul(Perspective(kVertical, kW / kH, 0.1f, 1000.f), ViewOf(0, 0));
    for (const auto& s : screens) {
        CHECK(Near(s.left * 2 + kW, s.screenW) && Near(s.bottom * 2 + kH, s.screenH));
        float ndcX = 0, ndcY = 0, x = 0, y = 0;
        // Straight ahead is the middle of the screen.
        ToNdc(projection, {0, 0, 1}, ndcX, ndcY);
        CHECK(PointerPixels(true, ndcX, ndcY, {0, 0, 1}, s.left, s.bottom, kW, kH, kMargin, x, y));
        CHECK(Near(x, s.screenW / 2, 0.01f) && Near(y, s.screenH / 2, 0.01f));
        // A turn puts it the pinhole's pixels from the middle, the same at every screen.
        ToNdc(projection, aim, ndcX, ndcY);
        CHECK(PointerPixels(true, ndcX, ndcY, aim, s.left, s.bottom, kW, kH, kMargin, x, y));
        CHECK(Near(x - s.screenW / 2, focal * aim.x / aim.z, 0.05f) && Near(y - s.screenH / 2, focal * aim.y / aim.z, 0.05f));
        // Off the picture: held inside it, never out over the bars.
        CHECK(PointerPixels(true, 3, -3, {0, 0, 1}, s.left, s.bottom, kW, kH, kMargin, x, y));
        CHECK(Near(x, s.left + kW - kMargin) && Near(y, s.bottom + kMargin));
        CHECK(PointerPixels(false, 0, 0, {-0.2f, 0.1f, -1}, s.left, s.bottom, kW, kH, kMargin, x, y));
        CHECK(Near(x, s.left + kMargin) && Near(y, s.bottom + kH - kMargin));
    }
}

// [widescreen] takes the game's bars off only over a camera that draws the whole screen: at 16:9,
// 21:9 and 32:9 a camera drawing it all, and not one held to a 2560x1440 part in the middle (Blue
// Prince's play camera at 5120x1440), nor one drawing into a texture.
void WholeScreen() {
    for (const int width : {2560, 3440, 5120}) {
        CHECK(DrawsWholeScreen(width, 1440, width, 1440, false));
        CHECK(!DrawsWholeScreen(width, 1440, width, 1440, true));
    }
    CHECK(!DrawsWholeScreen(3440, 1440, 2560, 1440, false));
    CHECK(!DrawsWholeScreen(5120, 1440, 2560, 1440, false));
    CHECK(!DrawsWholeScreen(2560, 1600, 2560, 1440, false));
    CHECK(!DrawsWholeScreen(0, 0, 0, 0, false));
}

void RunMathTests() {
    Frames();
    Matrices();
    HeldProjections();
    Turns();
    LocalPoses();
    ViewsFromFurtherAlong();
    WeaponViews();
    Pointer();
    PointerInPartOfScreen();
    CanvasOffsets();
    WorldCanvases();
    Widescreens();
    WholeScreen();
}
