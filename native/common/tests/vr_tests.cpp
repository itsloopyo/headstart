// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The game's side of standing inside it with a headset, engine apart: the block that says where the head
// is, the ring of pictures, the maths of an eye, and the pictures themselves, drawn on Windows' software
// renderer (WARP) and read back pixel by pixel.

#include <Windows.h>
#include <MinHook.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#define CAMERAUNLOCK_DX9_OVERLAY_IMPLEMENTATION
#define CAMERAUNLOCK_DX11_OVERLAY_IMPLEMENTATION
#define CAMERAUNLOCK_DX12_OVERLAY_IMPLEMENTATION
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/rendering/dx11_overlay.h>
#include <cameraunlock/rendering/dx9_overlay.h>
#include <cameraunlock/rendering/dx12_overlay.h>

#include "aim_marker_overlay.h"
#include "check.h"
#include "gpu.h"
#include "gpu12.h"
#include "gpu9.h"
#include "monitor_pace.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_share.h"
#include "stereo/stereo_split_d3d12.h"
#include "unity_vr.h"
#include "unity_vr_frames.h"
#include "vr/headset.h"
#include "vr/headset_up.h"
#include "vr/standing.h"
#include "vr/vr_math.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_publisher_d3d12.h"
#include "vr/vr_ring.h"
#include "vr/vr_slow_glass.h"
#include "vr/vr_view.h"
#include "vr_blocks.h"
#include "wine.h"

using namespace uht::vr;
namespace unity = uht::unity;
using Microsoft::WRL::ComPtr;
using uht::stereo::SharedPicture;
using uht::test::App;
using uht::test::F32;
using uht::test::Gpu;
using uht::test::NoProcess;
using uht::test::Gpu12;
using uht::test::Gpu9;
using uht::test::Image;
using uht::test::Near;
using uht::test::Px;
using uht::test::Same;
using uht::test::Shown;
using uht::test::U32;
using uht::test::U64;

namespace {

constexpr float kDeg = 3.14159265358979f / 180;

// A turn of `degrees` about the axis `axis`.
Quat About(std::size_t axis, float degrees) {
    Quat q{0, 0, 0, std::cos(degrees * kDeg / 2)};
    q[axis] = std::sin(degrees * kDeg / 2);
    return q;
}

Quat Times(const Quat& a, const Quat& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

bool SameTurn(const Quat& a, const Quat& b) {
    float dot = 0;
    for (std::size_t i = 0; i < 4; ++i) dot += a[i] * b[i];
    return std::fabs(dot) > 0.999999f;
}

void TestLevel() {
    std::printf("-- the level base\n");
    for (const float yaw : {0.0f, 35.0f, -120.0f, 179.0f})
        for (const float pitch : {0.0f, 40.0f, -89.0f, 90.0f, -90.0f})
            for (const float roll : {0.0f, 12.0f, -30.0f}) {
                // Straight up or down, a roll is a turn about the world's own axis: the two cannot be told apart.
                if (std::fabs(pitch) == 90 && roll != 0) continue;
                // Unity: y up, looking along z. Unreal: z up, looking along x.
                CHECK(SameTurn(Level(Times(Times(About(1, yaw), About(0, pitch)), About(2, roll)), 1), About(1, yaw)));
                CHECK(SameTurn(Level(Times(Times(About(2, yaw), About(1, pitch)), About(0, roll)), 2), About(2, yaw)));
            }
}

void TestAimDepth() {
    AimDepth depth;
    CHECK(Near(depth.Update(50, 0), 50, 1e-4));
    CHECK(Near(depth.Update(1, 10), 1, 1e-5));
    CHECK(Near(depth.Update(100, 60), 1 / 0.505, 1e-5));
    CHECK(Near(depth.Update(100, 110), 100, 1e-4));
    CHECK(Near(depth.Update(0.5f, 111), 0.5, 1e-5));
    CHECK(Near(depth.Update(500, 211), 100, 1e-4));
    CHECK(Near(depth.Update(0, 212), 0.2, 1e-5));
    CHECK(Near(depth.Update(10, 400), 10, 1e-5));
    for (int i = 1; i < 10; ++i) depth.Update(i % 2 ? 100.0f : 99.99999f, 400 + 10 * i);
    CHECK(Near(depth.Update(100, 500), 100, 1e-4));

    const unity::Placed eyes[2]{{{-0.064f, 0, 0}}, {{0.064f, 0, 0}}};
    const auto marks = [&](float z) { return unity::AimMarks(eyes, {}, {0, 0, z}, 2, depth, 500); };
    const auto nearPair = marks(1);
    CHECK(nearPair[0].shown && nearPair[1].shown && nearPair[0].opacity == 1);
    CHECK(Near(nearPair[0].right, 0.064, 1e-5) && Near(nearPair[1].right, -0.064, 1e-5));
    const auto fading = marks(0.7f);
    CHECK(Near(fading[0].opacity, 0.5, 1e-5) && fading[1].opacity == fading[0].opacity);
    CHECK(!marks(0.4f)[0].shown && !marks(0)[1].shown);

    const unity::Placed leaning[2]{{{-0.032f, 0, 0.35f}}, {{0.032f, 0, 0.35f}}};
    const auto close = unity::AimMarks(leaning, {}, {0, 0, 0.5f}, 1, depth, 700);
    CHECK(!close[0].shown && !close[1].shown);
}

void TestFreeAim() {
    View view;
    view.eyes[0].fov = {-50 * kDeg, 40 * kDeg, 0, 0};
    view.eyes[1].fov = {-40 * kDeg, 50 * kDeg, 0, 0};
    for (auto& eye : view.eyes) eye.fromHead.turn[3] = 1;
    CHECK(Near(AimLimitsOf(view).left, -15 * kDeg, 1e-5) && Near(AimLimitsOf(view).right, 15 * kDeg, 1e-5));
    view.turnAt = 60 * kDeg;
    const auto limits = AimLimitsOf(view);
    CHECK(Near(limits.left, -35 * kDeg, 1e-5) && Near(limits.right, 35 * kDeg, 1e-5));
    view.turnAt = 20 * kDeg;
    CHECK(Near(AimLimitsOf(view).left, -20 * kDeg, 1e-5) && Near(AimLimitsOf(view).right, 20 * kDeg, 1e-5));
    view.turnAt = 0;
    CHECK(AimLimitsOf(view).left == 0 && AimLimitsOf(view).right == 0);
    view.turnAt = 60 * kDeg;
    const auto left = About(1, 5), right = About(1, -8);
    std::copy(left.begin(), left.end(), view.eyes[0].fromHead.turn);
    std::copy(right.begin(), right.end(), view.eyes[1].fromHead.turn);
    const auto wide = AimLimitsOf(view);
    CHECK(Near(wide.left, -40 * kDeg, 1e-5) && Near(wide.right, 43 * kDeg, 1e-5));
    view.turnAt = kUsualTurnAt;
    CHECK(Near(AimLimitsOf(view).left, -15 * kDeg, 1e-5) && Near(AimLimitsOf(view).right, 15 * kDeg, 1e-5));
    for (auto& eye : view.eyes) eye.fov = {-5 * kDeg, 5 * kDeg, 0, 0};
    CHECK(AimLimitsOf(view).left == 0 && AimLimitsOf(view).right == 0);
    for (std::size_t up : {1u, 2u}) {
        Vec ahead{};
        ahead[(up + 1) % 3] = 1;
        Quat body = Level(About(up, 175), up);
        const auto aim = [&](float yaw, float expected) {
            const Quat camera = Times(About(up, yaw), About((up + 2) % 3, 60));
            body = Level(camera, up, limits, Turned(body, ahead));
            CHECK(SameTurn(body, About(up, expected)));
        };
        aim(-175, 175);
        aim(-150, 175);
        aim(-149, 176);
        aim(-135, -170);
        aim(-170, -170);
        aim(155, -170);
        aim(154, -171);
        aim(75, 110);
        for (int i = 0; i < 1000; ++i) aim(75, 110);
        CHECK(SameTurn(Level(About(up, -42), up, wide, ahead), About(up, -2)));
        CHECK(SameTurn(Level(About(up, 46), up, wide, ahead), About(up, 3)));
    }
}

void TestGround() {
    std::printf("-- the ground turns the player's body with it\n");
    const Vec ahead{0, 0, 1};
    const auto same = [](const Vec& a, const Vec& b) { return Near(a[0], b[0], 1e-5) && Near(a[1], b[1], 1e-5) && Near(a[2], b[2], 1e-5); };
    Ground ground;
    // Nothing turns by the first sight of a body, by a change to another one or back, or by standing on nothing.
    CHECK(ground.Turn(ahead, 7, About(1, 80)) == ahead);
    CHECK(ground.Turn(ahead, 8, About(1, 10)) == ahead);
    CHECK(ground.Turn(ahead, 7, About(1, 85)) == ahead);
    CHECK(ground.Turn(ahead, 0, About(1, 0)) == ahead && ground.Turn(ahead, 0, About(1, 40)) == ahead);
    CHECK(ground.Turn(ahead, 7, About(1, 20)) == ahead);
    // Its own turn, whatever way round it stands and whichever axis it turns about.
    CHECK(same(ground.Turn(ahead, 7, About(1, 50)), Turned(About(1, 30), ahead)));
    CHECK(same(ground.Turn(ahead, 7, Times(About(0, 90), About(1, 50))), Turned(About(0, 90), ahead)));
    // A player whose heading is not known yet does not get one.
    CHECK(same(ground.Turn({}, 7, About(1, 0)), {}));

    // A planet that turns 0.137 degrees a second under a player who stands still, for a minute at 90 frames a second: the
    // aim stays in the middle of the view. With no ground under them it goes to the side.
    const auto aside = [&](std::int64_t id) {
        Ground planet;
        Vec heading = ahead;
        float yaw = 0;
        for (int i = 0; i <= 60 * 90; ++i) {
            yaw = 0.137f * static_cast<float>(i) / 90;
            heading = planet.Turn(heading, id, Times(About(1, yaw), About(0, 63)));
            heading = Turned(Level(About(1, yaw), 1, {-35 * kDeg, 35 * kDeg}, heading), ahead);
        }
        return yaw - std::atan2(heading[0], heading[2]) / kDeg;
    };
    CHECK(Near(aside(7), 0, 0.05));
    CHECK(Near(aside(0), 8.22, 0.01));
}

void TestProjection() {
    std::printf("-- an eye's projection from its angles\n");
    // As a Quest 3's left eye has them, more to the outside than to the nose.
    const float left = -54 * kDeg, right = 40 * kDeg, up = 44 * kDeg, down = -52 * kDeg;
    const Edges e = EdgesOf(left, right, up, down);
    const std::array<float, 16> m = Projection(e, 0.1f, 1000);
    const auto put = [&](float x, float y, float z) {
        float out[4];
        for (std::size_t row = 0; row < 4; ++row) out[row] = m[row] * x + m[4 + row] * y + m[8 + row] * z + m[12 + row];
        return std::array<float, 3>{out[0] / out[3], out[1] / out[3], out[2] / out[3]};
    };
    for (const float ahead : {0.1f, 3.0f, 1000.0f}) {
        CHECK(Near(put(std::tan(left) * ahead, 0, -ahead)[0], -1, 1e-4) && Near(put(std::tan(right) * ahead, 0, -ahead)[0], 1, 1e-4));
        CHECK(Near(put(0, std::tan(up) * ahead, -ahead)[1], 1, 1e-4) && Near(put(0, std::tan(down) * ahead, -ahead)[1], -1, 1e-4));
    }
    CHECK(Near(put(0, 0, -0.1f)[2], -1, 1e-4) && Near(put(0, 0, -1000)[2], 1, 1e-3));
    // What is straight ahead of the eye is right of the picture's middle.
    CHECK(put(0, 0, -5)[0] > 0.2f && put(0, 0, -5)[1] > 0.1f);

    // Centred, it is in the middle, and all that was in the picture still is.
    const Fov even = Centred({left, right, up, down});
    CHECK(even.left == left && even.right == -left && even.up == -down && even.down == down);
    const std::array<float, 16> n = Projection(EdgesOf(even.left, even.right, even.up, even.down), 0.1f, 1000);
    CHECK(Near(n[8], 0, 1e-6) && Near(n[9], 0, 1e-6));
}

// The same head and eyes in Unity, whose z is ahead where OpenXR's is back.
void TestUnity() {
    std::printf("-- the player's eyes in Unity's world\n");
    const auto about = [](float x, float y, float z, float degrees) {
        const float half = degrees * kDeg / 2;
        return std::array<float, 4>{x * std::sin(half), y * std::sin(half), z * std::sin(half), std::cos(half)};
    };
    const auto at = [](const unity::Vector3& v, float x, float y, float z) { return Near(v.x, x, 1e-5) && Near(v.y, y, 1e-5) && Near(v.z, z, 1e-5); };
    const unity::Vector3 ahead{0, 0, 1}, above{0, 1, 0};

    // Turned to the left, looking up and tipped to the right, each by OpenXR's axes.
    std::array<float, 4> q = about(0, 1, 0, 30);
    CHECK(at(unity::Turned(unity::TurnFromOpenXr({q[0], q[1], q[2], q[3]}), ahead), -0.5f, 0, std::cos(30 * kDeg)));
    q = about(1, 0, 0, 30);
    CHECK(at(unity::Turned(unity::TurnFromOpenXr({q[0], q[1], q[2], q[3]}), ahead), 0, 0.5f, std::cos(30 * kDeg)));
    q = about(0, 0, 1, -30);
    CHECK(at(unity::Turned(unity::TurnFromOpenXr({q[0], q[1], q[2], q[3]}), above), 0.5f, std::cos(30 * kDeg), 0));

    // The game's camera faces along x, looks down and is tipped over: the eyes are level all the same.
    const unity::Quaternion camera = unity::Times({0, std::sin(45 * kDeg), 0, std::cos(45 * kDeg)},
                                                  unity::Times({std::sin(20 * kDeg), 0, 0, std::cos(20 * kDeg)}, {0, 0, std::sin(10 * kDeg), std::cos(10 * kDeg)}));
    const unity::Quaternion level = unity::Level(camera, {0, 2, 0});
    CHECK(at(unity::Turned(level, ahead), 1, 0, 0) && at(unity::Turned(level, above), 0, 1, 0));
    // The glass is 1 m ahead of the head on the shot's line however the head is turned, and upright by the camera.
    for (const float scale : {1.0f, 2.5f}) {
        for (const float yaw : {0.0f, 25.0f, -60.0f}) {
            const float h = yaw * kDeg / 2;
            const unity::Quaternion turned = unity::Times(level, {0, std::sin(h), 0, std::cos(h)});
            const unity::Vector3 side = unity::Turned(turned, {0.03f * scale, 0, 0}), head{4, 5, 6}, way = unity::Turned(camera, ahead);
            const unity::Placed eyes[2]{{{head.x - side.x, head.y - side.y, head.z - side.z}, turned}, {{head.x + side.x, head.y + side.y, head.z + side.z}, turned}};
            const auto glass = unity::GlassAt(eyes, {head.x + way.x * 30, head.y + way.y * 30, head.z + way.z * 30}, camera, scale);
            for (int i = 0; i < 2; ++i) {
                const auto world = [&](const uht::vr::Vec& v) { return unity::Turned(turned, {v[0] * scale, v[1] * scale, -v[2] * scale}); };
                const unity::Vector3 m = world(glass[i].middle), u = world(glass[i].up), r = world(glass[i].right);
                const unity::Vector3 up = unity::Turned(camera, above), right = unity::Turned(camera, {1, 0, 0});
                const float radius = std::tan(15 * kDeg) * scale;
                CHECK(glass[i].shown && at({eyes[i].position.x + m.x - head.x, eyes[i].position.y + m.y - head.y, eyes[i].position.z + m.z - head.z}, way.x * scale, way.y * scale, way.z * scale));
                CHECK(at(u, up.x * radius, up.y * radius, up.z * radius) && at(r, right.x * radius, right.y * radius, right.z * radius));
            }
            CHECK(!unity::GlassAt(eyes, head, camera, scale)[0].shown);
        }
    }
    // On the side of a planet, and under it: upright there, and ahead is where the camera looks along the ground.
    for (const unity::Vector3 up : {unity::Vector3{0, 0, -1}, unity::Vector3{0, -1, 0}, unity::Vector3{0, 0.6f, 0.8f}}) {
        const unity::Quaternion there = unity::Level(camera, up);
        const unity::Vector3 look = unity::Turned(camera, ahead), faces = unity::Turned(there, ahead);
        const float rise = look.x * up.x + look.y * up.y + look.z * up.z;
        const unity::Vector3 along{look.x - rise * up.x, look.y - rise * up.y, look.z - rise * up.z};
        const float length = std::sqrt(along.x * along.x + along.y * along.y + along.z * along.z);
        CHECK(at(unity::Turned(there, above), up.x, up.y, up.z) && at(faces, along.x / length, along.y / length, along.z / length));
    }

    Pose head{{0, 0, 0}, {0, 0, 0, 1}};
    const Pose rightEye{{0.032f, 0, 0}, {0, 0, 0, 1}};
    // At half the game's size, with the head leaned half a unit ahead. To the right of someone who faces along x is -z.
    unity::Placed eye = unity::EyeInWorld({10, 2, 5}, level, {0, 0, 0.5f}, head, rightEye, 0.5f);
    CHECK(at(eye.position, 10.5f, 2, 5 - 0.016f) && at(unity::Turned(eye.rotation, ahead), 1, 0, 0));
    // The head turned to the left by a right angle looks along z, and has its right eye to the right of that.
    q = about(0, 1, 0, 90);
    std::copy(q.begin(), q.end(), head.turn);
    eye = unity::EyeInWorld({10, 2, 5}, level, {0, 0, 0}, head, rightEye, 1);
    CHECK(at(eye.position, 10.032f, 2, 5) && at(unity::Turned(eye.rotation, ahead), 0, 0, 1));

    // A point is where a camera with that projection has it.
    const Mark mark = unity::MarkOn(eye, {11.032f, 1, 9});
    CHECK(mark.shown && Near(mark.right, 0.25, 1e-5) && Near(mark.up, -0.25, 1e-5));
    CHECK(!unity::MarkOn(eye, {10, 2, 4}).shown);

    // A camera that looks straight ahead has the whole of a lopsided picture in its own.
    const Edges e = EdgesOf(-54 * kDeg, 40 * kDeg, 44 * kDeg, -52 * kDeg);
    CHECK(Near(unity::FieldAround(e, 2), 104, 1e-3));
    CHECK(Near(unity::FieldAround(e, 0.5f), 2 * std::atan(2 * std::tan(54 * kDeg)) / kDeg, 1e-3));
}

constexpr unity::Quaternion kNoTurn{0, 0, 0, 1};

unity::Quaternion InUnity(const Quat& q) { return {q[0], q[1], q[2], q[3]}; }

// Where on the HUD's panel a head that is there sees a point, from -1 at its left and bottom edges to 1 at the others.
std::array<float, 2> OnHud(const unity::Quaternion& level, const unity::Quaternion& panel, const unity::Vector3& head, float scale,
                           const unity::Vector3& point) {
    const unity::Sight s = unity::SightOfHud({10, 2, 5}, level, panel, head, scale, 16.0f / 9);
    const Mark m = unity::MarkOn(s.at, point);
    CHECK(m.shown);
    return {2 * (m.right - s.edges.left) / (s.edges.right - s.edges.left) - 1, 2 * (m.up - s.edges.down) / (s.edges.up - s.edges.down) - 1};
}

float AcrossHud(const unity::Quaternion& level, const unity::Vector3& head, float scale, const unity::Vector3& point) {
    return OnHud(level, kNoTurn, head, scale, point)[0];
}

// Turned to where the player looks, the panel is a window all the same: a mark on it is where the line from the head to
// what it marks goes through it.
void TestTurnedPanel() {
    std::printf("-- the HUD's panel where the player looks\n");
    const auto minus = [](const unity::Vector3& a, const unity::Vector3& b) { return unity::Vector3{a.x - b.x, a.y - b.y, a.z - b.z}; };
    const auto dot = [](const unity::Vector3& a, const unity::Vector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const unity::Vector3 from{10, 2, 5};
    const unity::Quaternion level = InUnity(About(1, 90));
    for (const auto& [left, up] : {std::array{0.0f, -45.0f}, std::array{0.0f, 30.0f}, std::array{60.0f, 0.0f}, std::array{-140.0f, -70.0f}}) {
        const Quat xr = Times(About(1, left), About(0, up));
        const unity::Quaternion panel = unity::TurnFromOpenXr({xr[0], xr[1], xr[2], xr[3]});
        const unity::Quaternion turn = unity::Times(level, panel);
        const unity::Vector3 faces = unity::Turned(turn, {0, 0, 1}), right = unity::Turned(turn, {1, 0, 0}), above = unity::Turned(turn, {0, 1, 0});
        // Its left edge is no higher than its right one, and it is up that is up.
        CHECK(Near(right.y, 0, 1e-6) && above.y > 0 && Near(faces.y, std::sin(up * kDeg), 1e-6));
        const Edges centred = unity::SightOfHud(from, level, panel, {}, 1, 16.0f / 9).edges;
        CHECK(Near(centred.left, -0.7, 1e-6) && Near(centred.right, 0.7, 1e-6) && Near(centred.up, 0.39375, 1e-6) && Near(centred.down, -0.39375, 1e-6));
        for (const float scale : {1.0f, 3.0f})
            for (const unity::Vector3 lean : {unity::Vector3{0, 0, 0}, unity::Vector3{0.3f, -0.1f, 0.2f}, unity::Vector3{-0.2f, 0.15f, -0.3f}}) {
                const auto put = [&](float along, float x, float y) {
                    return unity::Vector3{from.x + scale * (faces.x * along + right.x * x + above.x * y), from.y + scale * (faces.y * along + right.y * x + above.y * y),
                                          from.z + scale * (faces.z * along + right.z * x + above.z * y)};
                };
                const unity::Vector3 leaned = unity::Turned(level, lean), middle = put(2, 0, 0);
                const unity::Vector3 head{from.x + leaned.x * scale, from.y + leaned.y * scale, from.z + leaned.z * scale};
                for (const unity::Vector3 mark : {put(1.5f, 0.2f, -0.1f), put(2, -1.4f, 0.7875f), put(40, 3, 5)}) {
                    const unity::Vector3 line = minus(mark, head);
                    const float share = dot(minus(middle, head), faces) / dot(line, faces);
                    const unity::Vector3 on = minus({head.x + line.x * share, head.y + line.y * share, head.z + line.z * share}, middle);
                    const std::array<float, 2> seen = OnHud(level, panel, lean, scale, mark);
                    CHECK(Near(seen[0], dot(on, right) / (1.4 * scale), 1e-3) && Near(seen[1], dot(on, above) / (0.7875 * scale), 1e-3));
                }
            }
    }
}

// A ceiling and a wall ahead, `up` and `ahead` cm from the eye, for a sphere as wide as an engine sweeps. One that touches
// either as it starts goes nowhere.
struct Corner {
    double up, ahead;
    static constexpr double kRadius = 15;
    static cameraunlock::camera::LeanObstruction Sweep(void* self, const cameraunlock::math::Vec3& from, const cameraunlock::math::Vec3& way, float most) {
        const auto& c = *static_cast<const Corner*>(self);
        double along = most;
        for (const auto& [gap, goes] : {std::pair{c.up - from.z, way.z}, std::pair{c.ahead - from.x, way.x}}) {
            if (gap <= kRadius) along = 0;
            else if (goes > 1e-6f) along = std::min(along, (gap - kRadius) / goes);
        }
        return {true, along < most, static_cast<float>(along)};
    }
};

void TestRiseAndLean() {
    namespace headset = uht::headset;
    namespace cu = cameraunlock::unreal;
    const auto from = [](Corner room, float raise, const Vec& lean) {
        View v;
        v.raise = raise;
        v.head.at[0] = lean[0], v.head.at[1] = lean[1] + raise, v.head.at[2] = lean[2];
        cameraunlock::camera::LeanClamp rise, leans;
        const auto stop = [&](cameraunlock::camera::LeanClamp& clamp, double skin) {
            return [&, skin](const cu::FVector& at, const cu::FVector& way) {
                clamp.SetSettings({static_cast<float>(skin), 0.9f});
                const auto to = clamp.Apply({static_cast<float>(at.X), static_cast<float>(at.Y), static_cast<float>(at.Z)},
                                            {static_cast<float>(way.X), static_cast<float>(way.Y), static_cast<float>(way.Z)}, 0.01f, &Corner::Sweep, &room);
                return cu::FVector{to.x, to.y, to.z};
            };
        };
        const cu::FQuat4d base{0, 0, 0, 1};
        return headset::FromClean({}, headset::Rise(v, base, 100), headset::Lean(v, base, 100), stop(rise, headset::kRiseSkinCm), stop(leans, 0));
    };
    const auto is = [](const cu::FVector& at, double x, double y, double z) { return Near(at.X, x, 1e-3) && Near(at.Y, y, 1e-3) && Near(at.Z, z, 1e-3); };
    CHECK(is(from({500, 500}, 0.3f, {0.2f, 0, -0.2f}), 20, 20, 30));
    // Under a low ceiling the whole lean to the side is left, with as much height as there is room for or with none.
    CHECK(is(from({20, 500}, 0.3f, {0.2f, 0, 0}), 0, 20, 4));
    CHECK(is(from({15.5, 500}, 0.3f, {0.2f, 0, 0}), 0, 20, 0));
    // A wall ahead takes from the lean to it and not from the height.
    CHECK(is(from({500, 25}, 0.3f, {0, 0, -0.2f}), 10, 0, 30));
    // The head itself goes up and down with the lean.
    CHECK(is(from({500, 500}, 0.3f, {0, -0.1f, 0}), 0, 0, 20) && is(from({500, 500}, 0, {0.1f, 0.1f, 0}), 0, 10, 10));
}

void TestSights() {
    const unity::Quaternion ahead = kNoTurn, right = InUnity(About(1, 90));
    // The panel is 2.8 m wide, 2 m ahead. What is where it is stays in its place on it wherever the head is.
    for (const float x : {-0.3f, 0.0f, 0.2f}) {
        CHECK(Near(AcrossHud(ahead, {x, 0.1f, 0.15f}, 1, {10.7f, 2, 7}), 0.5, 1e-4));
        CHECK(Near(AcrossHud(ahead, {x, 0, -0.1f}, 10, {-4, 2, 25}), -1, 1e-4));
        CHECK(Near(AcrossHud(right, {x, 0, 0}, 1, {12, 2, 4.3f}), 0.5, 1e-4));
    }
    // What is far away goes along with the head.
    CHECK(Near(AcrossHud(ahead, {0.14f, 0, 0}, 1, {10, 2, 1e6f}), 0.1, 1e-3));
    // Eyes that are raised see the world from there, through a panel that is where it was.
    const unity::Sight low = unity::SightOfHud({10, 2, 5}, right, ahead, {0.1f, -0.05f, 0.2f}, 3, 16.0f / 9);
    const unity::Sight high = unity::SightOfHud({10, 2, 5}, right, ahead, {0.1f, 0.15f, 0.2f}, 3, 16.0f / 9, 0.2f);
    CHECK(Near(high.at.position.y - low.at.position.y, 0.6, 1e-5) && Near(high.edges.up, low.edges.up, 1e-6) && Near(high.edges.down, low.edges.down, 1e-6));
    // It has the shape of the game's picture.
    const Edges wide = unity::SightOfHud({}, ahead, ahead, {}, 1, 32.0f / 9).edges, tv = unity::SightOfHud({}, ahead, ahead, {}, 1, 16.0f / 9).edges;
    CHECK(Near(wide.right, tv.right, 1e-6) && Near(2 * wide.up, tv.up, 1e-6) && Near(tv.down, -tv.up, 1e-6));
    // A head that leans through it.
    const unity::Sight through = unity::SightOfHud({}, ahead, ahead, {0, 0, 3}, 1, 16.0f / 9);
    CHECK(through.edges.right > through.edges.left && through.edges.up > through.edges.down && through.field < 180);

    // A canvas half as wide as its camera sees at that distance has its edge there, and each eye sees it on the panel's.
    for (const float x : {9.97f, 10.03f})
        for (const unity::Quaternion& turned : {ahead, InUnity(Times(About(1, 40), About(0, 50)))}) {
            constexpr float kReach = 0.2f, kAcross = 0.75f, kScale = 3;
            const unity::Vector3 from{10, 2, 5}, eye{x, 2.1f, 5.2f};
            const unity::OnPanel on = unity::CanvasOnPanel(eye, from, right, turned, kScale, kReach, kAcross);
            const float half = kReach / kAcross * on.grow;
            const unity::Vector3 side = unity::Turned(on.at.rotation, {half, 0, 0});
            const unity::Vector3 panel = unity::Turned(right, unity::Turned(turned, {1.4f * kScale, 0, 2 * kScale}));
            const unity::Vector3 to{on.at.position.x + side.x - eye.x, on.at.position.y + side.y - eye.y, on.at.position.z + side.z - eye.z};
            const unity::Vector3 want{from.x + panel.x - eye.x, from.y + panel.y - eye.y, from.z + panel.z - eye.z};
            const float share = kReach / (2 * kScale);
            CHECK(Near(to.x, want.x * share, 1e-5) && Near(to.y, want.y * share, 1e-5) && Near(to.z, want.z * share, 1e-5));
        }

    const unity::Placed eyes[2]{{{9.97f, 2, 5}, right}, {{10.03f, 2, 5}, right}};
    const Edges edges[2]{EdgesOf(-54 * kDeg, 40 * kDeg, 44 * kDeg, -52 * kDeg), EdgesOf(-40 * kDeg, 54 * kDeg, 44 * kDeg, -52 * kDeg)};
    const unity::Sight all = unity::SightOfEyes(eyes, edges, 1);
    CHECK(Near(all.at.position.x, 10, 1e-5) && Near(all.at.rotation.y, right.y, 1e-6));
    for (const Edges& e : edges) CHECK(all.edges.left < e.left && all.edges.right > e.right && all.edges.up > e.up && all.edges.down < e.down);
    CHECK(Near(all.field, 108 * 1.2, 1e-2) && Near(unity::FieldAround(all.edges, 1), all.field, 1e-2));

    // Some headsets' eyes are turned outwards. The head looks between them: by the left eye alone the character's head in
    // PEAK stood 3 degrees to the left. The same turn with its sign the other way is the same turn.
    for (const float sign : {1.0f, -1.0f}) {
        unity::Placed outwards[2]{{{9.97f, 2, 5}, InUnity(About(1, 45))}, {{10.03f, 2, 5}, InUnity(About(1, 35))}};
        unity::Quaternion& second = outwards[1].rotation;
        second = {second.x * sign, second.y * sign, second.z * sign, second.w * sign};
        const unity::Quaternion looks = unity::SightOfEyes(outwards, edges, 1).at.rotation, want = InUnity(About(1, 40));
        CHECK(Near(looks.x, want.x, 1e-5) && Near(looks.y, want.y, 1e-5) && Near(looks.z, want.z, 1e-5) && Near(looks.w, want.w, 1e-5));
    }
}

void TestRing() {
    std::printf("-- the ring of pictures\n");
    Ring ring;
    CHECK(ring.Take(0) == 0);
    ring.Drew(0, 100, 1);
    // On its way through the graphics card.
    CHECK(ring.Take(0) == 1);
    CHECK(!ring.Finished(0));
    CHECK(ring.Finished(1) == 0);
    CHECK(!ring.Finished(1));
    // It is shown, and another is drawn meanwhile.
    CHECK(ring.Take(0) == 1);
    ring.Drew(1, 101, 2);
    CHECK(ring.Finished(2) == 1);
    CHECK(ring.Take(0) == 0);
    // The app has not let go of the first one.
    CHECK(ring.Take(100) == 2);
    ring.Drew(2, 102, 3);
    ring.Drew(3, 103, 4);
    ring.Drew(4, 104, 5);
    // The last one is shown, one is read and three are on their way: this frame is not drawn.
    CHECK(!ring.Take(100));
    CHECK(ring.Take(0) == 0);
    // Two at once: the newer is shown, and the older never is.
    CHECK(ring.Finished(4) == 3);
    CHECK(ring.Take(100) == 1 && ring.Take(101) == 0);
    CHECK(ring.Finished(9) == 4);
    // The one shown is never drawn into, held or not.
    for (const std::uint64_t holds : {0ull, 100ull, 104ull}) {
        const std::optional<int> free = ring.Take(holds);
        CHECK(free && *free != 4 && !(holds == 100 && *free == 0));
    }
}

void TestView() {
    std::printf("-- the View\n");
    const DWORD process = NoProcess(1);
    ViewReader reader(process);
    CHECK(!reader.Read(0) && reader.Holds() == 0);
    App app(process);
    app.Write(1, 0x2'0000'0003);
    // It is not looked for in every frame.
    CHECK(!reader.Read(100));
    // Whether it is written still, or was left behind, shows at its next change.
    CHECK(!reader.Read(400));
    CHECK(!reader.Read(500));
    app.Write(1, 0x2'0000'0003);
    const std::optional<View> v = reader.Read(600);
    CHECK(v && v->id == 0x2'0000'0003 && v->width == 2064 && v->height == 2208);
    // A HeadStart from before the setting leaves it out.
    CHECK(v && v->turnAt == kUsualTurnAt);
    for (const float turnAt : {0.0f, 0.5f}) {
        app.turnAt = turnAt;
        app.Write(1, 0x2'0000'0003);
        const std::optional<View> told = reader.Read(600);
        CHECK(told && told->turnAt == turnAt);
    }
    // 20 cm of the head's height are the player's own setting, and the panel is where it is without them.
    CHECK(v && v->raise == 0);
    app.raiseMm = 200;
    app.Write(1, 0x2'0000'0003);
    const std::optional<View> raised = reader.Read(600);
    app.raiseMm = 0;
    CHECK(raised && Near(raised->raise, 0.2, 1e-6) && raised->head.at[1] == v->head.at[1] && raised->turnAt == 0.5f);
    if (raised) {
        View low = *raised;
        low.head.at[1] -= low.raise, low.raise = 0;
        CHECK(Near(FromPanel(*raised, raised->panel)[1], FromPanel(low, low.panel)[1], 1e-5) &&
              Near(FromPanel(*raised, raised->panel)[2], FromPanel(low, low.panel)[2], 1e-5));
    }
    if (v) {
        std::vector<float> read;
        const auto add = [&](const Pose& p) {
            read.insert(read.end(), std::begin(p.at), std::end(p.at));
            read.insert(read.end(), std::begin(p.turn), std::end(p.turn));
        };
        add(v->head);
        for (const Eye& eye : v->eyes) {
            add(eye.fromHead);
            read.insert(read.end(), {eye.fov.left, eye.fov.right, eye.fov.up, eye.fov.down});
        }
        read.insert(read.end(), std::begin(v->panel), std::end(v->panel));
        CHECK(read.size() == 33);
        for (std::size_t i = 0; i < read.size(); ++i) CHECK(read[i] == static_cast<float>(i) + 0.5f);
    }
    app.Put<std::uint64_t>(168, 0x3'0000'0004);
    CHECK(reader.Holds() == 0x3'0000'0004);

    // It stands still: a second later the app is gone.
    CHECK(reader.Read(1600).has_value());
    CHECK(reader.Ups() == 1);
    CHECK(!reader.Read(1601));
    app.Write(1, 7);
    CHECK(reader.Read(5000).has_value());
    CHECK(reader.Ups() == 2);
    // Half written: what was read before, for as long as it is new enough.
    app.Put<std::uint32_t>(8, ++app.sequence_);
    app.Put<std::uint64_t>(16, 8);
    const std::optional<View> before = reader.Read(5100);
    CHECK(before && before->id == 7);
    CHECK(!reader.Read(6001));
    app.Put<std::uint32_t>(8, ++app.sequence_);
    CHECK(reader.Read(6100).has_value());
    // The session has ended.
    app.Write(0, 9);
    CHECK(!reader.Read(6200));
    app.Write(1, 10);
    CHECK(reader.Read(6300).has_value());
    // Another version of the block is none of ours.
    app.Write(1, 11);
    app.Put<std::uint32_t>(4, 1);
    CHECK(!reader.Read(9000));
}

// Two apps that ask one game for a size of their own, turn about, had an engine make all it draws into again 150 times.
void TestSizeSettles() {
    std::printf("-- another size\n");
    const DWORD process = NoProcess(6);
    ViewReader reader(process);
    App app(process);
    double now = 1000;
    std::uint64_t id = 0;
    const auto asks = [&](std::uint32_t width) {
        app.Write(1, ++id);
        app.Put<std::uint32_t>(156, width);
        const std::optional<View> v = reader.Read(now += 10);
        return v ? v->width : 0;
    };
    asks(2064);
    // The first one is taken at once.
    CHECK(asks(2064) == 2064);
    for (int i = 0; i < 300; ++i) CHECK(asks(i % 2 ? 2064 : 2112) == 2064);
    for (int i = 0; i < 50; ++i) CHECK(asks(1648) == 2064);
    CHECK(asks(1648) == 1648);
    // So is one that VR comes up with again.
    app.Write(0, ++id);
    CHECK(!reader.Read(now += 10));
    CHECK(asks(1240) == 1240);
}

void TestAwait() {
    std::printf("-- the headset's next frame\n");
    const DWORD process = NoProcess(3);
    const auto took = [](auto&& wait) {
        const auto from = std::chrono::steady_clock::now();
        wait();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    ViewReader reader(process);
    // There is no app to wait for.
    CHECK(took([&] { reader.Await(0, 5000); }) < 1000);
    App app(process);
    app.Write(1, 1);
    reader.Read(1000);
    CHECK(reader.Sequence() == 2);
    CHECK(took([&] { reader.Await(2, 60); }) >= 60);
    // One was written since.
    CHECK(took([&] { reader.Await(0, 5000); }) < 1000);
    std::thread writes;
    // Timed from before the thread starts, as a busy machine may run it first.
    const double waited = took([&] {
        writes = std::thread([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            app.Put<std::uint32_t>(8, ++app.sequence_);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            app.Put<std::uint32_t>(8, ++app.sequence_);
        });
        reader.Await(2, 5000);
    });
    writes.join();
    CHECK(waited >= 95 && waited < 2000);
}

// The byte offsets are those of the table in share.rs.
void TestBlock() {
    std::printf("-- the picture's block\n");
    uht::stereo::PictureShare share;
    const Shown block;
    const auto handle = [](std::uintptr_t v) { return reinterpret_cast<HANDLE>(v); };
    share.Shown(handle(0x1234), 4000, 2200);
    CHECK(std::memcmp(block.at, "HST3", 4) == 0 && U32(block.at, 4) == 1 && U32(block.at, 12) == 4000 && U32(block.at, 16) == 2200);
    CHECK(U64(block.at, 24) == 0x1234 && U64(block.at, 32) == 1 && U64(block.at, 48) == 0);
    uht::stereo::Inside inside;
    inside.id = 0x5'0000'0006;
    inside.hudId = 0x9'0000'000A;
    for (int i = 0; i < 8; ++i) inside.fov[i / 4][i % 4] = static_cast<float>(i) / 10;
    inside.hud = handle(0x77);
    inside.hudWidth = 1920;
    inside.hudHeight = 1080;
    share.Shown(handle(0x1238), 4128, 2208, inside);
    CHECK(U32(block.at, 4) == 3 && U32(block.at, 8) == 4 && U32(block.at, 12) == 4128 && U32(block.at, 16) == 2208);
    CHECK(U64(block.at, 24) == 0x1238 && U64(block.at, 32) == 2 && U64(block.at, 40) == 0x9'0000'000A && U64(block.at, 48) == 0x5'0000'0006);
    for (std::size_t i = 0; i < 8; ++i) CHECK(F32(block.at, 56 + i * 4) == static_cast<float>(i) / 10);
    CHECK(U64(block.at, 88) == 0x77 && U32(block.at, 96) == 1920 && U32(block.at, 100) == 1080);
    // What reads version 1 alone finds its own again.
    share.None();
    CHECK(U32(block.at, 4) == 1 && U64(block.at, 24) == 0 && U64(block.at, 40) == 0 && U64(block.at, 48) == 0 && U64(block.at, 88) == 0 && U64(block.at, 32) == 2);
}

// HeadStart was updated while the game ran, and writes a View that the one in the game cannot read. The app hears which
// one that reads from the picture's block, whether or not the game has ever had a picture for it.
void TestOtherView() {
    std::printf("-- a View of another version\n");
    const DWORD process = NoProcess(5);
    const auto reads = [process](std::uint32_t version) {
        ViewReader reader(process);
        CHECK(!reader.Read(0));
        CHECK(!Shown::There(process));
        App app(process);
        for (std::uint64_t id = 1; id < 4; ++id) {
            app.Write(1, id);
            app.Put<std::uint32_t>(4, version);
            CHECK(reader.Read(1000 + static_cast<double>(id)).has_value() == (version == 2 && id > 1));
        }
        const Shown block(process);
        CHECK(std::memcmp(block.at, "HST3", 4) == 0 && U32(block.at, 4) == 1 && U32(block.at, 20) == 2 && U64(block.at, 24) == 0);
    };
    for (const std::uint32_t version : {1u, 2u, 3u}) reads(version);

    // It leaves the version of a picture that is shown alone, and a picture leaves this alone.
    uht::stereo::PictureShare share;
    share.Shown(reinterpret_cast<HANDLE>(0x1234), 40, 20, {});
    const HANDLE told = uht::stereo::TellViewVersion(GetCurrentProcessId(), 7);
    const Shown block;
    CHECK(told && U32(block.at, 4) == 3 && U32(block.at, 20) == 7);
    share.Shown(reinterpret_cast<HANDLE>(0x1234), 40, 20);
    CHECK(U32(block.at, 4) == 1 && U32(block.at, 20) == 7);
    share.None();
    CHECK(U32(block.at, 20) == 7);
    CloseHandle(told);
}

const Px kRed{200, 0, 0}, kBlue{0, 0, 200}, kGreen{0, 220, 0}, kGrey{100, 100, 100}, kNothing{0, 0, 0, 0};
constexpr int kW = 80, kH = 60;

struct Player {
    Gpu gpu;
    ViewReader view{NoProcess(2)};
    std::unique_ptr<PublisherD3D11> publisher = std::make_unique<PublisherD3D11>(gpu.device.Get(), view);
    Shown block;
    std::uint64_t frames = U64(block.at, 32);
    std::uint64_t last = 0, pictures = 0;
    // Shows it and answers the picture at `handle` once the app may read it.
    Image Show(const Drawn& d, std::size_t handle = 24, std::optional<uht::stereo::PointerNow> pointer = std::nullopt) {
        CHECK(publisher->Show(d, pointer));
        CHECK(block.After(frames));
        ++frames;
        if (d.id != last) pictures += d.id != 0;
        if (d.id) last = d.id;
        return Open(handle);
    }
    Image Open(std::size_t handle) {
        ComPtr<ID3D11Texture2D> picture;
        if (FAILED(gpu.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, handle))), IID_PPV_ARGS(&picture))))
            throw std::runtime_error("OpenSharedResource");
        return gpu.Read(picture.Get());
    }
};

Drawn World(ID3D11Texture2D* left, ID3D11Texture2D* right, ID3D11Texture2D* hud) {
    Drawn d;
    d.id = 42;
    d.hudId = 41;
    d.eyes[0] = left;
    d.eyes[1] = right;
    d.fov[0] = {-0.9f, 0.7f, 0.8f, -0.8f};
    d.fov[1] = {-0.7f, 0.9f, 0.8f, -0.8f};
    d.screen = hud;
    return d;
}

void TestCursor() {
    if (uht::test::SkippedUnderWine("its Direct3D 11 has no fence")) return;
    Player p;
    const auto screen = p.gpu.Texture(Image(kW, kH, kGreen));
    Drawn flat;
    flat.screen = screen.Get();
    const uht::stereo::PointerNow arrow{LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)), 0.25f, 0.25f, kW, kH};
    const Image hidden = p.Show(flat);
    const Image shown = p.Show(flat, 24, arrow);
    int changed = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            if (!Same(shown.At(x, y), hidden.At(x, y))) ++changed;
            CHECK(Same(shown.At(x, y), shown.At(x + kW, y)));
        }
    CHECK(changed > 0 && p.Show(flat).px == hidden.px);
    CHECK(p.gpu.Complaints() == 0);
}

void TestPictures() {
    std::printf("-- the pictures\n");
    if (uht::test::SkippedUnderWine("its Direct3D 11 has no fence")) return;
    Player p;
    Image left(kW, kH, kRed), right(kW, kH, kBlue);
    left.Set(3, 5, kGreen);
    right.Set(3, 5, kGrey);
    // An sRGB target keeps what would go to a monitor, and it goes on as it is.
    const auto l = p.gpu.Texture(left, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB), r = p.gpu.Texture(right, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    const auto hud = p.gpu.Texture(Image(kW, kH, kNothing));
    Drawn d = World(l.Get(), r.Get(), hud.Get());
    Image both = p.Show(d);
    CHECK(both.w == kW * 2 && both.h == kH && Same(both.At(0, 0), kRed) && Same(both.At(kW - 1, kH - 1), kRed) && Same(both.At(kW, 0), kBlue));
    CHECK(Same(both.At(3, 5), kGreen) && Same(both.At(kW + 3, 5), kGrey) && both.At(3, 5).a == 255);
    CHECK(U32(p.block.at, 4) == 3 && U64(p.block.at, 48) == 42 && U64(p.block.at, 40) == 41 && U32(p.block.at, 12) == kW * 2 && U32(p.block.at, 16) == kH);
    CHECK(F32(p.block.at, 56) == -0.9f && F32(p.block.at, 72 + 4) == 0.9f && U32(p.block.at, 96) == kW && U32(p.block.at, 100) == kH);
    const std::uint64_t first = U64(p.block.at, 24);

    d.upsideDown = true;
    d.id = 43;
    both = p.Show(d);
    CHECK(Same(both.At(3, kH - 6), kGreen) && Same(both.At(kW + 3, kH - 6), kGrey) && Same(both.At(3, 5), kRed));
    // A picture of its own, and not the one HeadStart may be reading.
    CHECK(U64(p.block.at, 24) != first && U64(p.block.at, 48) == 43);
    d.upsideDown = false;

    // Both eyes in one picture.
    Image pair(kW * 2, kH, kRed);
    pair.Fill(kW, 0, kW * 2, kH, kBlue);
    pair.Set(3, 5, kGreen);
    pair.Set(kW + 3, 5, kGrey);
    const auto one = p.gpu.Texture(pair);
    Drawn together = World(one.Get(), nullptr, hud.Get());
    together.together = true;
    for (const bool upsideDown : {false, true}) {
        together.upsideDown = upsideDown;
        const int y = upsideDown ? kH - 6 : 5;
        both = p.Show(together);
        CHECK(both.w == kW * 2 && Same(both.At(3, y), kGreen) && Same(both.At(kW + 3, y), kGrey) && Same(both.At(kW - 1, 9), kRed) && Same(both.At(kW, 9), kBlue));
    }

    // Straight ahead of each eye, which is off the middle of its picture, and one that is up and to the right.
    constexpr int kWide = 1000, kTall = 750;
    const auto bigLeft = p.gpu.Texture(Image(kWide, kTall, kRed)), bigRight = p.gpu.Texture(Image(kWide, kTall, kBlue));
    Drawn aimed = World(bigLeft.Get(), bigRight.Get(), hud.Get());
    aimed.marks[0] = {true, 0, 0};
    aimed.marks[1] = {true, 0.3f, 0.4f};
    both = p.Show(aimed);
    const auto column = [](const Fov& f, float right) { return static_cast<int>(kWide * (right - std::tan(f.left)) / (std::tan(f.right) - std::tan(f.left))); };
    const auto row = [](const Fov& f, float up) { return static_cast<int>(kTall * (std::tan(f.up) - up) / (std::tan(f.up) - std::tan(f.down))); };
    const int x0 = column(aimed.fov[0], 0), y0 = row(aimed.fov[0], 0), x1 = column(aimed.fov[1], 0.3f), y1 = row(aimed.fov[1], 0.4f);
    CHECK(x0 > kWide / 2 + 50 && both.At(x0, y0).g > 200 && both.At(kWide + x1, y1).g > 200);
    CHECK(Same(both.At(x0 - 8, y0), kRed) && Same(both.At(x0, y0 + 8), kRed) && Same(both.At(kWide + x1 + 8, y1), kBlue));

    aimed.marks[0].opacity = 0.5f;
    aimed.marks[1].opacity = 0;
    const Image faded = p.Show(aimed);
    CHECK(std::abs(2 * faded.At(x0, y0).g - both.At(x0, y0).g) <= 2);
    CHECK(Same(faded.At(kWide + x1, y1), kBlue));

    aimed.marks[0] = {true, 0, 0, 1, 0.05f};
    aimed.marks[1] = {true, 0.3f, 0.4f};
    const Image ringed = p.Show(aimed);
    const int out = column(aimed.fov[0], 0.05f) - x0, over = y0 - row(aimed.fov[0], 0.05f);
    CHECK(out > 12 && ringed.At(x0, y0).g > 200);
    const auto lit = [&](int x, int y) {
        int most = 0;
        for (int d = -1; d <= 1; ++d) most = std::max({most, int{ringed.At(x + d, y).g}, int{ringed.At(x, y + d).g}});
        return most > 200;
    };
    CHECK(lit(x0 + out, y0) && lit(x0 - out, y0) && lit(x0, y0 + over) && lit(x0, y0 - over));
    CHECK(Same(ringed.At(x0 + out / 2, y0), kRed) && Same(ringed.At(x0 + out * 2, y0), kRed));
    CHECK(Same(ringed.At(kWide + x1 + out, y1), kBlue));

    // The game's reticle round the mark: a half that covers, one that lets half of the world through, and nothing outside it.
    Image halves(20, 20, kNothing);
    halves.Fill(0, 0, 10, 20, {0, 0, 255, 255});
    halves.Fill(10, 0, 20, 10, {128, 64, 0, 128});
    const auto reticle = p.gpu.Texture(halves);
    aimed.marks[0] = {.shown = true, .reticle = {true, {0, 0, -3}, {0.3f, 0, 0}, {0, 0.3f, 0}}};
    aimed.reticle = reticle.Get();
    const Image round = p.Show(aimed);
    const int reach = column(aimed.fov[0], 0.1f) - x0;
    CHECK(reach > 25 && Same(round.At(x0 - reach / 2, y0 + reach / 2), {0, 0, 255, 255}) && Same(round.At(x0 + reach / 2, y0 + reach / 2), kRed));
    const Px mixed = round.At(x0 + reach / 2, y0 - reach / 2);
    CHECK(std::abs(mixed.r - (128 + 200 * 127 / 255)) <= 2 && std::abs(mixed.g - 64) <= 2);
    CHECK(Same(round.At(x0 - reach - 4, y0), kRed) && round.At(x0, y0).g > 200 && Same(round.At(kWide + x1 + 8, y1), kBlue));
    // The head tipped by a right angle: the reticle's top is to the eye's right, and what was at its left is above.
    aimed.marks[0].reticle.right = {0, -0.3f, 0}, aimed.marks[0].reticle.up = {0.3f, 0, 0};
    const Image tipped = p.Show(aimed);
    CHECK(Same(tipped.At(x0 + reach / 2, y0 - reach / 2), {0, 0, 255, 255}) && Same(tipped.At(x0 - reach / 2, y0 - reach / 2), {0, 0, 255, 255}));
    CHECK(std::abs(tipped.At(x0 + reach / 2, y0 + reach / 2).g - 64) <= 2 && Same(tipped.At(x0 - reach / 2, y0 + reach / 2), kRed));
    // Twice as far off, it is half as large.
    aimed.marks[0].reticle = {true, {0, 0, -6}, {0.3f, 0, 0}, {0, 0.3f, 0}};
    const Image further = p.Show(aimed);
    CHECK(Same(further.At(x0 - reach / 4, y0 + reach / 4), {0, 0, 255, 255}) && Same(further.At(x0 - reach * 3 / 4, y0 + reach / 4), kRed));

    // No world: the whole screen, for each eye.
    Drawn flat;
    flat.screen = l.Get();
    both = p.Show(flat);
    CHECK(both.w == kW * 2 && Same(both.At(3, 5), kGreen) && Same(both.At(kW + 3, 5), kGreen) && Same(both.At(kW * 2 - 1, kH - 1), kRed));
    CHECK(U64(p.block.at, 48) == 0 && U64(p.block.at, 88) == 0 && U64(p.block.at, 40) == 0 && U32(p.block.at, 4) == 3);

    // Glass 1 m straight ahead of the head, for eyes 3 cm to its sides: over both eyes' middles, red, blue, green and grey
    // by its quarters, with a light dot on the shot, and nothing else of the eyes changed.
    Image quarters(256, 256, kGreen);
    quarters.Fill(128, 0, 256, 128, kBlue);
    quarters.Fill(0, 128, 128, 256, kGrey);
    quarters.Fill(128, 128, 256, 256, {250, 120, 0});
    const auto inGlass = p.gpu.Texture(quarters);
    Drawn through = World(bigLeft.Get(), bigRight.Get(), hud.Get());
    for (int eye = 0; eye < 2; ++eye) through.glass[eye] = uht::vr::GlassAt({eye ? 0.03f : -0.03f, 0, 0}, {0, 0, -1}, {1, 0, 0}, {0, 1, 0});
    CHECK(Same(p.Show(through).At(x0, y0), kRed));  // the engine has not drawn what is in it yet
    through.magnified = inGlass.Get();
    for (const bool upsideDown : {false, true}) {
        through.upsideDown = upsideDown;
        both = p.Show(through);
        for (int eye = 0; eye < 2; ++eye) {
            const Fov& f = through.fov[eye];
            const float aside = eye ? -0.03f : 0.03f;
            const auto at = [&](float right, float up) { return both.At(eye * kWide + column(f, right + aside), row(f, up)); };
            const Px world = eye ? kBlue : kRed;
            CHECK(Same(at(-0.1f, 0.1f), upsideDown ? kGrey : kGreen, 2) && Same(at(0.1f, 0.1f), upsideDown ? Px{250, 120, 0} : kBlue, 2));
            CHECK(Same(at(-0.1f, -0.1f), upsideDown ? kGreen : kGrey, 2) && Same(at(0.1f, -0.1f), upsideDown ? kBlue : Px{250, 120, 0}, 2));
            CHECK(at(0, 0).r > 200 && at(0, 0).g > 200 && at(0, 0).b > 200);
            // Its rim, 15 degrees out, and the world beyond.
            CHECK(at(0.268f, 0).r < 30 && at(0.268f, 0).b < 30 && Same(at(0.30f, 0), world) && Same(at(0.2f, 0.22f), world));
        }
    }
    through.upsideDown = false;
    // A camera's has no cross, and is the picture through and through.
    for (auto& glass : through.glass) glass.cross = false;
    both = p.Show(through);
    {
        const Fov& f = through.fov[0];
        const auto at = [&](float right, float up) { return both.At(column(f, right + 0.03f), row(f, up)); };
        CHECK(Same(at(-0.01f, 0.01f), kGreen, 2) && Same(at(0.01f, -0.01f), {250, 120, 0}, 2) && Same(at(0.05f, 0.003f), kBlue, 2) && at(0.268f, 0).r < 30);
    }
    for (auto& glass : through.glass) glass.cross = true;
    CHECK(p.Show(through).At(column(through.fov[0], 0.03f), row(through.fov[0], 0)).r > 200);
    // The black a flat scope lays over the screen is left off the HUD, and its own marks are not. Without glass it stays.
    Image scope(kW, kH, {2, 0, 3, 255});
    scope.Set(9, 9, {200, 100, 0, 255});
    const auto flatScope = p.gpu.Texture(scope);
    through.screen = flatScope.Get();
    Image panel = p.Show(through, 88);
    CHECK(panel.At(20, 20).a == 0 && Same(panel.At(9, 9), {200, 100, 0}) && panel.At(9, 9).a == 255);
    // Its soft inner edge goes with it.
    scope.Set(30, 30, {0, 0, 0, 120});
    const auto softScope = p.gpu.Texture(scope);
    through.screen = softScope.Get();
    CHECK(p.Show(through, 88).At(30, 30).a == 0);
    // A black box under subtitles is no scope: it leaves the picture's corners alone, or all but one of them.
    Image box(kW, kH, kNothing);
    box.Fill(0, 40, 60, kH, {0, 0, 0, 255});
    const auto subtitles = p.gpu.Texture(box);
    through.screen = subtitles.Get();
    CHECK(p.Show(through, 88).At(20, 50).a == 255);
    through.screen = flatScope.Get();
    through.glass[0].shown = through.glass[1].shown = false;
    panel = p.Show(through, 88);
    CHECK(panel.At(20, 20).a == 255);
    CHECK(Same(p.Open(24).At(x0, y0), kRed));

    // More frames than there are pictures.
    for (int i = 0; i < 12; ++i) p.Show(d);
    CHECK(p.gpu.Complaints() == 0);
    // Counted once for each View they were drawn from.
    CHECK(p.pictures > 0 && p.view.Pictures() == p.pictures);
    const std::uint64_t before = p.view.Pictures();
    d.id += 1;
    p.Show(d);
    CHECK(p.view.Pictures() == before + 1);

    p.publisher.reset();
    CHECK(U32(p.block.at, 4) == 1 && U64(p.block.at, 24) == 0);
}

void TestPictures12() {
    std::printf("-- the pictures of a Direct3D 12 game\n");
    if (uht::test::SkippedUnderWine("it has no D3D11On12")) return;
    Gpu12 game;
    Gpu headset;
    ViewReader view{NoProcess(3)};
    std::optional<PublisherD3D12> publisher;
    publisher.emplace(game.device.Get(), game.queue.Get(), view);
    CHECK(publisher->On(game.device.Get(), game.queue.Get()) && !publisher->On(game.device.Get(), nullptr));
    const Shown block;
    std::uint64_t frames = U64(block.at, 32);
    const auto open = [&](std::size_t handle) {
        ComPtr<ID3D11Texture2D> picture;
        if (FAILED(headset.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, handle))), IID_PPV_ARGS(&picture))))
            throw std::runtime_error("OpenSharedResource");
        return headset.Read(picture.Get());
    };
    const auto show = [&](const Drawn12& d) {
        CHECK(publisher->Show(d));
        CHECK(block.After(frames));
        ++frames;
        return open(24);
    };
    Image left(kW, kH, kRed), right(kW, kH, kBlue), hud(kW, kH, kNothing);
    left.Set(3, 5, kGreen);
    right.Set(3, 5, kGrey);
    hud.Set(9, 9, {200, 100, 0, 255});
    const auto l = game.Texture(left, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    const auto r = game.Texture(right, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    const auto back = game.Texture(hud, D3D12_RESOURCE_STATE_PRESENT);
    Drawn12 d;
    d.id = 42;
    d.hudId = 41;
    d.eyes[0] = l.Get();
    d.eyes[1] = r.Get();
    d.eyesState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    d.fov[0] = {-0.9f, 0.7f, 0.8f, -0.8f};
    d.fov[1] = {-0.7f, 0.9f, 0.8f, -0.8f};
    d.screen = back.Get();
    Image both = show(d);
    CHECK(both.w == kW * 2 && both.h == kH && Same(both.At(3, 5), kGreen) && Same(both.At(kW + 3, 5), kGrey) && Same(both.At(0, 0), kRed) && Same(both.At(kW, 0), kBlue));
    CHECK(U32(block.at, 4) == 3 && U64(block.at, 48) == 42 && U64(block.at, 40) == 41 && F32(block.at, 56) == -0.9f && U32(block.at, 96) == kW);
    const Image panel = open(88);
    CHECK(Same(panel.At(9, 9), {200, 100, 0}) && panel.At(9, 9).a == 255 && panel.At(0, 0).a == 0);

    // A HUD that is over nothing only in a picture of its own, and over black on the screen (Resident Evil 7).
    Image opaque = hud;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
            if (opaque.At(x, y).a == 0) opaque.Set(x, y, {0, 0, 0, 255});
    const auto screen = game.Texture(opaque, D3D12_RESOURCE_STATE_PRESENT);
    const auto alone = game.Texture(hud, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Drawn12 apart = d;
    apart.screen = screen.Get();
    apart.hud = alone.Get();
    apart.hudState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    apart.eyeBehind = apart.linearBlend = true;
    both = show(apart);
    CHECK(Same(both.At(3, 5), kGreen) && Same(both.At(kW, 0), kBlue));
    const Image without = open(88);
    CHECK(without.At(0, 0).a == 0 && without.At(9, 9).a == 255);
    const Image mirror = game.Read(screen.Get(), D3D12_RESOURCE_STATE_PRESENT);
    CHECK(Same(mirror.At(9, 9), {200, 100, 0}, 2) && Same(mirror.At(0, 0), kRed, 2));
    CHECK(Same(game.Read(alone.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET).At(9, 9), {200, 100, 0}));

    // What is seen in the glass, in a state of its own, and left in it.
    const auto inGlass = game.Texture(Image(64, 64, {250, 120, 0}), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Drawn12 through = d;
    through.magnified = inGlass.Get();
    through.magnifiedState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    for (uht::vr::Glass& glass : through.glass) glass = uht::vr::GlassAt({}, {0, 0, -1}, {1, 0, 0}, {0, 1, 0});
    both = show(through);
    const float wide = std::tan(0.9f) + std::tan(0.7f);
    const auto on = [&](float right) { return both.At(static_cast<int>(kW * (std::tan(0.9f) + right) / wide), kH / 2 - 6); };
    CHECK(Same(on(-0.12f), {250, 120, 0}, 2) && Same(on(0.12f), {250, 120, 0}, 2) && Same(on(0.4f), kRed));
    CHECK(Same(game.Read(inGlass.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE).At(3, 5), {250, 120, 0}));
    // With the HUD as well a submission holds four pictures, and lets go of all of them.
    const auto refs = [](ID3D12Resource* r) { return r->AddRef(), r->Release(); };
    const ULONG before[2] = {refs(alone.Get()), refs(inGlass.Get())};
    apart.magnified = inGlass.Get();
    apart.magnifiedState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    std::ranges::copy(through.glass, apart.glass);
    both = show(apart);
    CHECK(Same(on(0.12f), {250, 120, 0}, 2));
    CHECK(refs(alone.Get()) > before[0] && refs(inGlass.Get()) > before[1]);
    through.magnified = nullptr;
    CHECK(Same((both = show(through), on(0.12f)), kRed));
    for (int i = 0; i < 40; ++i) show(d);
    CHECK(refs(alone.Get()) == 1 && refs(inGlass.Get()) == 1);

    // Both in one that the game copies into, whose first row is the bottom one, drawn on a queue of its own.
    ComPtr<ID3D12CommandQueue> other;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    CHECK(SUCCEEDED(game.device->CreateCommandQueue(&desc, IID_PPV_ARGS(&other))));
    const auto eyes = uht::stereo::MakeEyes(game.device.Get(), kW * 2, kH, DXGI_FORMAT_R8G8B8A8_UNORM);
    Image pair(kW * 2, kH, kRed);
    pair.Fill(kW, 0, kW * 2, kH, kBlue);
    pair.Set(3, 5, kGreen);
    game.Paint(eyes.Get(), pair, D3D12_RESOURCE_STATE_COMMON, false);
    Drawn12 one = d;
    one.id = 43;
    one.eyes[0] = eyes.Get();
    one.eyes[1] = nullptr;
    one.eyesState = D3D12_RESOURCE_STATE_COMMON;
    one.together = one.upsideDown = true;
    one.drawnOn = other.Get();
    both = show(one);
    CHECK(both.w == kW * 2 && Same(both.At(3, kH - 6), kGreen) && Same(both.At(kW - 1, 5), kRed) && Same(both.At(kW, 5), kBlue));

    // No world: the whole screen, for each eye.
    Drawn12 flat;
    flat.screen = l.Get();
    flat.screenState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    both = show(flat);
    CHECK(Same(both.At(3, 5), kGreen) && Same(both.At(kW + 3, 5), kGreen) && U64(block.at, 48) == 0 && U64(block.at, 88) == 0);

    // The next frame's HUD starts at nothing, and what the game owns is in the states it was in.
    publisher->Clear(back.Get(), game.queue.Get());
    CHECK(game.Read(back.Get(), D3D12_RESOURCE_STATE_PRESENT).At(9, 9).a == 0);
    CHECK(Same(game.Read(l.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET).At(3, 5), kGreen));

    for (int i = 0; i < 12; ++i) show(i % 2 ? d : one);
    // Nothing of the game's back buffer is held, as it may resize its swap chain at any time.
    CHECK((back.Get()->AddRef(), back.Get()->Release()) == 1);
    publisher.reset();
    CHECK(U32(block.at, 4) == 1 && U64(block.at, 24) == 0);
    CHECK(game.Complaints() == 0 && headset.Complaints() == 0);
}

// An engine that draws its scene into a picture of ours and its HUD into the back buffer: SplitD3D12, whose pictures
// the publisher shows and has cleared.
void TestSplitPublished12() {
    std::printf("-- the scene and the HUD of a Direct3D 12 game, taken apart\n");
    if (uht::test::SkippedUnderWine("it has no D3D11On12")) return;
    constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    struct Through final : uht::stereo::Clears12 {
        PublisherD3D12* to = nullptr;
        bool Clear(ID3D12Resource* next, ID3D12CommandQueue* on) override {
            if (to) to->Clear(next, on);
            return to != nullptr;
        }
        void ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn) override {
            if (to) to->ClearEyes(eyes, state, drawnOn);
        }
    } nobody, through;
    Gpu12 game;
    Gpu headset;
    ViewReader view{NoProcess(3)};
    std::optional<PublisherD3D12> publisher;
    publisher.emplace(game.device.Get(), game.queue.Get(), view);
    through.to = &*publisher;
    const Shown block;
    std::uint64_t frames = U64(block.at, 32);
    CHECK(MH_Initialize() == MH_OK);
    auto split = std::make_unique<uht::stereo::SplitD3D12>(nobody);
    Image pair(kW * 2, kH, kRed);
    pair.Fill(kW, 0, kW * 2, kH, kBlue);
    pair.Set(3, 5, kGreen);
    const Image blank(kW, kH, kNothing);
    Image hud = blank;
    hud.Set(9, 9, {200, 100, 0, 255});
    const auto eyes = game.Texture(Image(kW * 2, kH, kGrey), kRead);
    const auto back = game.Texture(Image(kW, kH, kGrey));
    std::uint64_t id = 0;
    const auto present = [&] {
        const std::optional<uht::stereo::Pictures12> frame = split->Presenting(game.device.Get(), game.queue.Get(), back.Get());
        Drawn12 d;
        d.screen = back.Get();
        if (frame) {
            d.id = ++id;
            d.eyes[0] = frame->eyes;
            d.eyesState = frame->eyesState;
            d.together = true;
            d.drawnOn = frame->drawnOn;
            d.eyeBehind = true;
        }
        CHECK(publisher->Show(d) && block.After(frames));
        ++frames;
        if (frame) {
            const Image window = game.Read(back.Get());
            CHECK(Same(window.At(40, 30), kRed) && Same(window.At(kW - 1, 30), kRed) && Same(window.At(9, 9), {200, 100, 0}));
        }
        if (frame) publisher->ClearEyes(frame->eyes, frame->eyesState, frame->drawnOn);
        split->Presented(back.Get(), game.queue.Get());
        return frame.has_value();
    };
    split->Watch(eyes.Get());
    // Who shows the pictures so far clears nothing, so no HUD would be by itself.
    for (int i = 0; i < 3; ++i) CHECK(!present() && !split->Ready());
    CHECK(Same(game.Read(back.Get()).At(9, 9), kGrey));
    split->ShownBy(through);
    CHECK(!present() && split->Ready());
    for (int i = 0; i < 3; ++i) {
        CHECK(game.Read(back.Get()).px == blank.px);
        game.Paint(eyes.Get(), pair, kRead);
        split->Submitted(game.queue.Get(), 1, &game.last);
        split->Drew(4);
        // Unnamed: a copy into the back buffer that a barrier names is the engine's scene under its HUD.
        game.Paint(back.Get(), hud, D3D12_RESOURCE_STATE_COMMON, false);
        if (!present()) throw std::runtime_error("the scene and the HUD were not taken apart");
        const auto open = [&](std::size_t handle) {
            ComPtr<ID3D11Texture2D> picture;
            if (FAILED(headset.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, handle))), IID_PPV_ARGS(&picture))))
                throw std::runtime_error("OpenSharedResource");
            return headset.Read(picture.Get());
        };
        const Image both = open(24), panel = open(88);
        CHECK(U64(block.at, 48) == id && both.w == kW * 2 && Same(both.At(3, 5), kGreen) && Same(both.At(kW - 1, 5), kRed) && Same(both.At(kW, 5), kBlue));
        CHECK(Same(panel.At(9, 9), {200, 100, 0}) && panel.At(9, 9).a == 255 && panel.At(0, 0).a == 0);
        // Known from here on for eyes that nothing was drawn into.
        const Image taken = game.Read(eyes.Get(), kRead);
        CHECK(Same(taken.At(3, 5), {0, 1, 0, 0}) && taken.At(3, 5).a == 0 && Same(taken.At(kW + 3, 5), {0, 1, 0, 0}));
    }
    split.reset();
    publisher.reset();
    CHECK(MH_Uninitialize() == MH_OK);
    CHECK(game.Complaints() == 0 && headset.Complaints() == 0);
}

// A colour in linear light and back, 0 to 255.
float Light(int v) {
    const float c = static_cast<float>(v) / 255;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
int Stored(float light) { return static_cast<int>(std::lround(255 * (light <= 0.0031308f ? light * 12.92f : 1.055f * std::pow(light, 1 / 2.4f) - 0.055f))); }

// A game under a headset of 90 frames a second, with a clock that is the test's.
struct Paced {
    SlowGlass slow;
    double now = 5000;
    double frame = 1e6;
    std::uint64_t pictures = 0, ups = 1;
    int drops = 0;
    std::optional<SlowGlass::Drop> last;

    bool Step(bool through, double ms) {
        now += ms;
        frame += ms * 0.09;
        ++pictures;
        const bool draws = slow.Update(through, static_cast<std::uint64_t>(frame), pictures, ups, now);
        if (slow.Dropped()) {
            ++drops;
            last = slow.Dropped();
        }
        return draws;
    }
    // Whether the last frame had the glass.
    bool For(double seconds, bool through, double ms) {
        bool draws = false;
        for (const double end = now + seconds * 1000; now < end;) draws = Step(through, ms);
        return draws;
    }
};

void TestSlowGlass() {
    std::printf("-- a scope that the game cannot draw in time\n");
    {
        Paced fast;
        CHECK(!fast.For(3, false, 1000 / 90.0) && fast.For(20, true, 1000 / 90.0) && !fast.For(1, false, 1000 / 90.0));
        // 50 of 90 is no pleasure, but over half.
        CHECK(fast.For(20, true, 20) && fast.drops == 0);
    }
    {
        Paced slow;
        slow.For(3, false, 11);
        // It stays through what it takes to start and one whole second.
        CHECK(slow.For(1.4, true, 85) && slow.drops == 0);
        CHECK(!slow.For(0.6, true, 85) && slow.drops == 1 && !slow.last->forGood);
        CHECK(std::fabs(slow.last->pictures - 1000 / 85.0) < 2 && std::fabs(slow.last->frames - 90) < 2);
        // Without the glass it is fast again, and the glass stays away until the scope is lowered.
        CHECK(!slow.For(5, true, 11) && slow.drops == 1);
        slow.For(2, false, 11);
        CHECK(slow.Step(true, 11));
        CHECK(!slow.For(3, true, 85) && slow.drops == 2 && slow.last->forGood);
        for (int i = 0; i < 3; ++i) {
            slow.For(2, false, 11);
            CHECK(!slow.For(3, true, 11));
        }
        // VR off and on.
        ++slow.ups;
        slow.For(2, false, 11);
        CHECK(slow.For(3, true, 11) && slow.drops == 2);
        slow.For(2, false, 11);
        CHECK(!slow.For(3, true, 85) && slow.drops == 3 && !slow.last->forGood);
    }
    {
        // Only two in a row are for good, and a scope that is up for a moment says nothing.
        Paced now_and_then;
        for (int i = 0; i < 4; ++i) {
            now_and_then.For(2, false, 11);
            now_and_then.For(3, true, 85);
            CHECK(now_and_then.drops == i + 1 && !now_and_then.last->forGood);
            now_and_then.For(2, false, 11);
            CHECK(now_and_then.For(4, true, 11));
        }
        now_and_then.For(2, false, 11);
        now_and_then.For(3, true, 85);
        now_and_then.For(2, false, 11);
        now_and_then.For(0.3, true, 11);
        now_and_then.For(2, false, 11);
        now_and_then.For(3, true, 85);
        CHECK(now_and_then.last->forGood);
    }
    {
        Paced hitches;
        hitches.For(3, false, 11);
        hitches.For(1, true, 11);
        for (int i = 0; i < 5; ++i) {
            CHECK(hitches.Step(true, 900));
            CHECK(hitches.For(1, true, 11));
        }
        // A menu with the scope up, and a headset that nobody wears.
        CHECK(hitches.Step(true, 20000) && hitches.For(2, true, 11));
        for (int i = 0; i < 200; ++i) CHECK(hitches.slow.Update(true, 0, hitches.pictures, 1, hitches.now += 85));
        CHECK(hitches.For(2, true, 11) && hitches.drops == 0);
    }
    {
        // As slow with the scope down.
        Paced always;
        always.For(5, false, 85);
        CHECK(always.For(10, true, 85) && always.drops == 0);
    }
    {
        // One hitch just before the scope goes up does not make a game that is fast enough a slow one.
        Paced hitch;
        hitch.For(3, false, 1000 / 60.0);
        hitch.Step(false, 600);
        hitch.For(0.9, false, 1000 / 60.0);
        CHECK(!hitch.For(3, true, 85) && hitch.drops == 1);
        // A slow glass that is left alone, as the game was slow before it, is not one that kept up.
        hitch.For(3, false, 85);
        CHECK(hitch.For(3, true, 85) && hitch.drops == 1);
        hitch.For(3, false, 11);
        CHECK(!hitch.For(3, true, 85) && hitch.last->forGood);
    }
    {
        // Many pictures of few Views are not many new ones.
        ViewReader reader{NoProcess(5)};
        for (const std::uint64_t id : {0, 7, 7, 7, 8, 0, 8, 9}) reader.Finished(id);
        CHECK(reader.Pictures() == 3 && reader.Ups() == 0);
    }
}

void TestZoom() {
    std::printf("-- how much a scope magnifies\n");
    uht::vr::Zoom zoom;
    double now = 0;
    const auto frame = [&](double fov, bool through, bool aiming) { return zoom.Update(fov, through, aiming, now += 16); };
    CHECK(frame(40, true, true) == 1);  // nothing to compare with yet
    for (int i = 0; i < 200; ++i) CHECK(frame(90, false, false) == 1);
    // The game eases in. Iron sights are no glass and do not change what the zoom is measured from.
    for (int i = 0; i < 400; ++i) CHECK(frame(70, false, true) == 1);
    CHECK(frame(88, true, true) == 1);
    CHECK(std::fabs(frame(40, true, true) - 1 / std::tan(20 * 3.14159265 / 180)) < 1e-3);
    for (int i = 0; i < 2000; ++i) frame(40, true, true);
    CHECK(std::fabs(frame(40, true, true) - 1 / std::tan(20 * 3.14159265 / 180)) < 1e-3);
    // Out again it stays a little longer than it took to come, and a view that is widened has none.
    CHECK(frame(82, true, true) > 1.1 && frame(86, true, true) == 1 && frame(82, true, true) == 1);
    CHECK(frame(120, true, true) == 1 && frame(0, true, true) == 1 && frame(40, false, true) == 1);

    // A headset put on with the scope up: the hip was seen in flat play, and VR's first frame comes seconds after the last.
    uht::vr::Zoom putOn;
    for (int i = 0; i < 200; ++i) putOn.Update(90, false, false, i * 16);
    CHECK(putOn.Update(40, true, true, 9000) > 2.7);

    // The game's setting is taken at once, whatever was seen before, and from the first frame.
    CHECK(std::fabs(zoom.Update(40, true, true, now += 16, 100) - std::tan(50 * 3.14159265 / 180) / std::tan(20 * 3.14159265 / 180)) < 1e-3);
    CHECK(uht::vr::Zoom{}.Update(40, true, true, 5, 90) > 2.7);

    // Outer Wilds' signalscope goes no wider than 60 degrees, which magnifies 1.103 times at the game's setting of 65.
    // Outlast's camcorder is 83 degrees against 90 when it is not zoomed at all, and its profile puts that out.
    const auto after = [&](double fov, double setting, double goes) {
        uht::vr::Zoom fresh;
        fresh.Update(10, true, true, 0, setting, goes);
        return fresh.Update(fov, true, true, 16, setting, goes);
    };
    CHECK(after(60, 65, uht::vr::Zoom::kGoes) > 1.1 && after(83, 90, uht::vr::Zoom::kGoes) > 1.1);
    CHECK(after(83, 90, 1.14) == 1 && after(82, 90, 1.14) > 1.14);
    // A game that zooms for plain sights as well: no glass for them, and a scope keeps its own on the way down to the hip.
    uht::vr::Zoom sights;
    const auto aims = [&](double fov) { return sights.Update(fov, true, true, 0, 90, uht::vr::Zoom::kGoes, 2); };
    CHECK(aims(60) == 1 && aims(25) > 4 && aims(60) > 1.7 && aims(89) == 1 && aims(60) == 1);

    // A zoom that rests at the edge, a quarter of a degree to and fro, puts the glass up or away once at most.
    for (const double goes : {uht::vr::Zoom::kGoes, 1.14})
        for (double rest = 75; rest < 90; rest += 0.05) {
            uht::vr::Zoom resting;
            bool up = resting.Update(40, true, true, 0, 90, goes) > 1;
            int turns = 0;
            for (int i = 1; i < 60; ++i) {
                const bool is = resting.Update(rest + (i % 2 ? 0.25 : -0.25), true, true, i * 16, 90, goes) > 1;
                turns += is != up;
                up = is;
            }
            CHECK(turns <= 1);
        }

    // Over a new distance it goes in a few frames both ways, and where it comes up it is at once.
    uht::vr::GlassDepth depth;
    CHECK(depth.Update(3, 5000) == 3);
    const float first = depth.Update(50, 5011);
    CHECK(first > 3 && first < 3.5f);
    float last = first;
    for (int i = 2; i < 100; ++i) last = depth.Update(50, 5000 + i * 11);
    CHECK(last > 45);
    CHECK(depth.Update(3, 6100) > 20 && std::fabs(depth.Update(8, 9000) - 8) < 1e-4);

    // Through it, half a degree of the world is as many times wider as the game says.
    CHECK(std::fabs(uht::vr::GlassLens(1) - std::tan(15 * 3.14159265f / 180)) < 1e-6 && std::fabs(uht::vr::GlassLens(4) * 4 - uht::vr::GlassLens(1)) < 1e-6);
    uht::vr::View view{};
    view.width = 2000;
    view.eyes[0].fov = {-0.9f, 0.7f, 0.8f, -0.8f};
    const int pixels = uht::vr::GlassPixels(view);
    CHECK(pixels % 64 == 0 && pixels >= 508 && pixels < 508 + 64);
    view.width = 9000;
    CHECK(uht::vr::GlassPixels(view) == 1024);
}

void TestHud() {
    std::printf("-- the HUD's colour and cover\n");
    if (uht::test::SkippedUnderWine("its Direct3D 11 has no fence")) return;
    Player p;
    const auto eye = p.gpu.Texture(Image(kW, kH, kRed));
    const auto show = [&](const Image& i, bool linear, bool squared) {
        const auto hud = p.gpu.Texture(i);
        Drawn d = World(eye.Get(), eye.Get(), hud.Get());
        d.linearBlend = linear;
        d.alphaSquared = squared;
        return p.Show(d, 88);
    };
    // The game's picture lies between bars of black, with a caption in one and the HUD's own black in the picture.
    {
        const Px black{0, 0, 0, 255};
        Image barred(kW, kH, kNothing);
        barred.Fill(0, 0, kW, 3, black);
        barred.Fill(0, kH - 3, kW, kH, {2, 2, 2, 255});
        barred.Set(0, 0, {200, 100, 0, 255});
        barred.Set(4, 1, {200, 100, 0, 255});
        barred.Set(5, 5, black);
        const auto hud = p.gpu.Texture(barred);
        Drawn d = World(eye.Get(), eye.Get(), hud.Get());
        CHECK(p.Show(d, 88).At(2, 1).a == 255);
        d.inside[1] = 3, d.inside[2] = kW, d.inside[3] = kH - 3;
        const Image clear = p.Show(d, 88);
        CHECK(clear.At(2, 0).a == 0 && clear.At(2, 2).a == 0 && clear.At(2, kH - 3).a == 0 && clear.At(2, kH - 1).a == 0);
        CHECK(Same(clear.At(4, 1), {200, 100, 0}) && clear.At(4, 1).a == 255 && clear.At(5, 5).a == 255);

        // Lifted by the game's brightness setting, with a caption's black edge on one, and a screen that fades to white.
        barred.Fill(0, 0, kW, 3, {40, 40, 40, 255});
        barred.Fill(0, kH - 3, kW, kH, {40, 40, 40, 255});
        barred.Set(4, 1, {200, 100, 0, 255});
        barred.Set(5, 1, black);
        const auto lifted = p.gpu.Texture(barred);
        d.screen = lifted.Get();
        const Image grey = p.Show(d, 88);
        CHECK(grey.At(2, 0).a == 0 && grey.At(2, kH - 1).a == 0);
        CHECK(grey.At(4, 1).a == 255 && Same(grey.At(5, 1), black) && grey.At(5, 1).a == 255 && grey.At(5, 5).a == 255);
        // Only below, where the last corner says it.
        d.inside[1] = 0;
        const Image below = p.Show(d, 88);
        CHECK(below.At(2, 0).a == 255 && below.At(2, kH - 1).a == 0);
        d.inside[1] = 3;
        const auto white = p.gpu.Texture(Image(kW, kH, {255, 255, 255, 255}));
        d.screen = white.Get();
        CHECK(p.Show(d, 88).At(2, 0).a == 255);

        // Bars at the sides, on a screen wide enough for its HUD to be made smaller by three.
        Image sides(5120, 1440, kNothing);
        sides.Fill(0, 0, 1280, 1440, black);
        sides.Fill(3840, 0, 5120, 1440, black);
        sides.Fill(2000, 600, 2100, 700, black);
        const auto wide = p.gpu.Texture(sides);
        d.screen = wide.Get();
        d.inside[0] = 1280, d.inside[1] = 0, d.inside[2] = 3840, d.inside[3] = 1440;
        const Image open = p.Show(d, 88);
        CHECK(open.At(100, 240).a == 0 && open.At(426, 240).a == 0 && open.At(1280, 240).a == 0 && open.At(1700, 240).a == 0 && open.At(683, 216).a == 255);
    }
    const int half = Stored(Light(200) / 2);
    // White-ish text at half cover, blended with stored values: 100 over nothing is 200 at a half.
    Image i(kW, kH, {100, 100, 100, 128});
    i.Set(0, 0, kNothing);
    i.Set(1, 0, {200, 100, 0, 255});
    Image got = show(i, false, false);
    CHECK(Same(got.At(9, 9), {half, half, half}, 2) && std::abs(got.At(9, 9).a - 128) <= 1);
    CHECK(Same(got.At(0, 0), kNothing) && got.At(0, 0).a == 0 && Same(got.At(1, 0), {200, 100, 0}) && got.At(1, 0).a == 255);
    // High on Life's health bar adds light and covers nothing. Over a background of a fifth it comes out as in the game,
    // where the two are added as the screen shows them, and half covered likewise.
    {
        Image glows(kW, kH, {0, 120, 60, 0});
        glows.Set(1, 0, {178, 178, 178, 128});
        glows.Set(2, 0, {129, 129, 129, 128});
        glows.Set(3, 0, {5, 5, 5, 0});
        got = show(glows, false, false);
        const auto over = [](int hud, int cover) { return Stored(Light(hud) + Light(51) * (1 - static_cast<float>(cover) / 255)); };
        const Px bar = got.At(9, 9), part = got.At(1, 0);
        CHECK(bar.a == 0 && bar.r == 0 && std::abs(over(bar.g, 0) - 171) <= 2 && std::abs(over(bar.b, 0) - 111) <= 2);
        CHECK(std::abs(part.a - 128) <= 1 && std::abs(over(part.g, 128) - 203) <= 2);
        // White that covers half, a step over its cover by rounding, is as bright as without the step.
        CHECK(got.At(2, 0).g >= 187);
        // The edges of a glow's picture that are not seen in the game are not lifted into sight.
        CHECK(got.At(3, 0).g <= 8);
        // All of the light there is, and no more.
        CHECK(Same(show(Image(kW, kH, {255, 255, 255, 0}), false, false).At(9, 9), {Stored(1 - Light(51)), Stored(1 - Light(51)), Stored(1 - Light(51))}, 2));
    }
    // Blended in linear light it is what the headset wants already.
    got = show(Image(kW, kH, {half, half, half, 128}), true, false);
    CHECK(Same(got.At(9, 9), {half, half, half}) && std::abs(got.At(9, 9).a - 128) <= 1);
    // The cover times itself: a quarter is a half.
    got = show(Image(kW, kH, {half, half, half, 64}), true, true);
    CHECK(std::abs(got.At(9, 9).a - 128) <= 1);

    // A wide screen's is made smaller, in linear light and with nothing left out.
    Image wide(5120, 1440, kNothing);
    wide.Fill(0, 0, 5120, 1, {255, 255, 255, 255});
    got = show(wide, true, false);
    CHECK(got.w == 5120 / 3 && got.h == 1440 / 3);
    const int third = Stored(1 / 3.0f);
    CHECK(Same(got.At(700, 0), {third, third, third}, 2) && std::abs(got.At(700, 0).a - 85) <= 1 && got.At(700, 1).a == 0);
}

// Where the game's picture lies comes with the frame it was drawn for, on each way to the headset.
void TestHeadsetBars() {
    std::printf("-- black bars, by way of the headset\n");
    if (uht::test::SkippedUnderWine("it has no D3D11On12")) return;
    App app(GetCurrentProcessId());
    uht::headset::Headset headset;
    for (int i = 0; i < 100 && !headset.Up(); ++i) {
        app.Write(1, 42);
        headset.Look(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(headset.Up() && headset.Now());
    if (!headset.Now()) return;
    Image barred(kW, kH, kNothing);
    barred.Fill(0, 0, kW, 3, {0, 0, 0, 255});
    const Image pair(kW * 2, kH, kRed);
    Gpu gpu;
    const auto panel = [&](const Shown& block) {
        ComPtr<ID3D11Texture2D> picture;
        if (!U64(block.at, 88)) throw std::runtime_error("the frame has no HUD panel");
        if (FAILED(gpu.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, 88))), IID_PPV_ARGS(&picture))))
            throw std::runtime_error("OpenSharedResource");
        return gpu.Read(picture.Get());
    };
    // The bar is black in a frame that says nothing of it, and gone in one that does.
    const auto check = [&](const auto& show) {
        const Shown block;
        const std::uint64_t frames = U64(block.at, 32);
        show(headset.Draw());
        CHECK(block.After(frames));
        CHECK(panel(block).At(2, 1).a == 255);
        const int slot = headset.Draw();
        headset.InsideAt(slot, {0, 3, kW, kH});
        show(slot);
        CHECK(block.After(frames + 1));
        CHECK(panel(block).At(2, 1).a == 0);
        headset.Down();
    };
    {
        const auto eyes = gpu.Texture(pair), hud = gpu.Texture(barred);
        check([&](int slot) { headset.Show(gpu.device.Get(), hud.Get(), uht::stereo::SplitD3D11::Pictures{eyes.Get(), hud.Get()}, slot); });

        // Half cover, which reaches the headset as it is where the game blended it in linear light.
        const auto half = gpu.Texture(Image(kW, kH, {100, 100, 100, 128}));
        const auto shown = [&] {
            const Shown block;
            const std::uint64_t frames = U64(block.at, 32);
            headset.Show(gpu.device.Get(), half.Get(), uht::stereo::SplitD3D11::Pictures{eyes.Get(), half.Get()}, headset.Draw());
            CHECK(block.After(frames));
            return panel(block).At(9, 9);
        };
        CHECK(!Same(shown(), {100, 100, 100}, 8));
        headset.HudWrites({true, false});
        CHECK(Same(shown(), {100, 100, 100}, 1));
        headset.HudWrites({});
        headset.Down();
    }
    {
        Gpu12 game;
        const auto eyes = game.Texture(pair, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_R8G8B8A8_UNORM);
        // Each frame's own, as the left eye is put behind the HUD in it.
        const ComPtr<ID3D12Resource> backs[2] = {game.Texture(barred, D3D12_RESOURCE_STATE_PRESENT), game.Texture(barred, D3D12_RESOURCE_STATE_PRESENT)};
        int frame = 0;
        check([&](int slot) {
            uht::stereo::Pictures12 drawn;
            drawn.eyes = eyes.Get();
            drawn.eyesState = D3D12_RESOURCE_STATE_RENDER_TARGET;
            headset.Show(game.device.Get(), game.queue.Get(), backs[frame++].Get(), drawn, slot);
        });
    }
}

void TestEyeBehind() {
    std::printf("-- the left eye behind the HUD, for the game's own window\n");
    if (uht::test::SkippedUnderWine("its Direct3D 11 has no fence")) return;
    struct Never final : Progress {
        void After(std::uint64_t, HANDLE) override {}
        std::uint64_t Reached() const override { return 0; }
    };
    Gpu gpu;
    ViewReader view{NoProcess(4)};
    PublisherD3D11 publisher(gpu.device.Get(), view, std::make_unique<Never>());
    // Two eyes of 80 x 60 in one picture, the left one red over green and the right one blue, and a window of 40 x 20.
    Image pair(kW * 2, kH, kBlue);
    pair.Fill(0, 0, kW, kH / 2, kRed);
    pair.Fill(0, kH / 2, kW, kH, kGreen);
    const auto eyes = gpu.Texture(pair, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    Image hud(40, 20, kNothing);
    hud.Set(5, 5, {200, 100, 0, 255});
    hud.Set(6, 5, {0, 0, 100, 128});
    {
        const auto window = gpu.Texture(hud);
        Drawn d = World(eyes.Get(), nullptr, window.Get());
        d.together = true;
        CHECK(publisher.Show(d) && gpu.Read(window.Get()).px == hud.px);
    }
    const auto srgb = gpu.Texture(hud, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    Drawn mirror = World(eyes.Get(), nullptr, srgb.Get());
    mirror.together = mirror.eyeBehind = true;
    ComPtr<ID3D11RenderTargetView> drawing;
    if (FAILED(gpu.device->CreateRenderTargetView(eyes.Get(), nullptr, &drawing))) throw std::runtime_error("CreateRenderTargetView");
    for (int i = 1; i < 9; ++i) {
        const bool upsideDown = i % 2 != 0;
        const auto window = gpu.Texture(hud);
        Drawn d = World(eyes.Get(), nullptr, window.Get());
        d.together = d.eyeBehind = true;
        d.upsideDown = upsideDown;
        gpu.context->OMSetRenderTargets(1, drawing.GetAddressOf(), nullptr);
        // Also while every picture is on its way to the headset.
        CHECK(publisher.Show(d) == (i < Ring::kSlots));
        const Image got = gpu.Read(window.Get());
        const Px over = upsideDown ? kGreen : kRed, under = upsideDown ? kRed : kGreen;
        CHECK(Same(got.At(0, 0), over) && Same(got.At(39, 8), over) && Same(got.At(0, 11), under) && Same(got.At(39, 19), under));
        CHECK(Same(got.At(5, 5), {200, 100, 0}));
        CHECK(Same(got.At(6, 5), {over.r * 127 / 255, over.g * 127 / 255, 100 + over.b * 127 / 255}, 1));
    }
    publisher.Show(mirror);
    for (const bool linear : {false, true}) {
        const int blue = linear ? Stored(Light(200) / 2) : 100;
        const auto overlay = gpu.Texture(Image(kW, kH, {0, 0, blue, 64}));
        Drawn unity = World(eyes.Get(), nullptr, overlay.Get());
        unity.together = unity.eyeBehind = unity.alphaSquared = true;
        unity.linearBlend = linear;
        publisher.Show(unity);
        CHECK(Same(gpu.Read(overlay.Get()).At(5, 5), {blue, 0, blue}, 2));
    }
    CHECK(Same(gpu.Read(srgb.Get()).At(0, 0), kRed, 1));
    CHECK(gpu.Complaints() == 0);
}

UINT g_sync = 0, g_flags = 0;

HRESULT __stdcall PresentAsAsked(IDXGISwapChain*, UINT sync, UINT flags) {
    g_sync = sync;
    g_flags = flags;
    return DXGI_STATUS_OCCLUDED;
}

void TestPresentUnsynced() {
    auto& present = cameraunlock::rendering::detail::State().origPresent;
    present = &PresentAsAsked;
    const auto asked = [&](UINT sync, UINT flags) {
        const HRESULT hr = present(nullptr, sync, flags);
        return hr == DXGI_STATUS_OCCLUDED && g_flags == flags ? static_cast<int>(g_sync) : -1;
    };
    uht::view::PresentUnsynced(false);
    CHECK(present == &PresentAsAsked && asked(1, DXGI_PRESENT_TEST) == 1);
    // As each frame asks for it again.
    for (int i = 0; i < 2; ++i) {
        uht::view::PresentUnsynced(true);
        CHECK(asked(1, DXGI_PRESENT_TEST) == 0 && asked(2, 0) == 0 && asked(0, 0) == 0);
    }
    uht::view::PresentUnsynced(false);
    CHECK(asked(2, 0) == 2);
    uht::view::PresentUnsynced(true);
    CHECK(asked(1, 0) == 0);
    uht::view::PresentUnsynced(false);
    CHECK(asked(1, 0) == 1);
    present = nullptr;
}

// The frames of `perSecond` that go to a monitor of `hz` in a second.
int ShownInASecond(int perSecond, UINT interval, UINT hz) {
    uht::view::MonitorPace pace;
    int shown = 0;
    for (int i = 0; i < perSecond; ++i) shown += pace.Shows(5000 + i * 1000.0 / perSecond, interval, hz);
    return shown;
}

void TestMonitorPace() {
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_IMMEDIATE, 60) == 90);
    // None that comes sooner than the monitor takes one, by which the game would wait.
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_ONE, 60) == 45);
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_DEFAULT, 60) == 45);
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_ONE, 0) == 45);
    // Every one where the monitor is the faster.
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_ONE, 165) == 90);
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_TWO, 60) == 23);
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_THREE, 60) == 18);
    CHECK(ShownInASecond(90, D3DPRESENT_INTERVAL_FOUR, 60) == 13);
}

int g_presents9 = 0, g_chainPresents9 = 0;
HRESULT __stdcall Present9(IDirect3DDevice9* device, const RECT*, const RECT*, HWND, const RGNDATA*) {
    ++g_presents9;
    // As where Direct3D makes the one by way of the other.
    ComPtr<IDirect3DSwapChain9> chain;
    device->GetSwapChain(0, &chain);
    return cameraunlock::rendering::detail9::State().origSwapChainPresent(chain.Get(), nullptr, nullptr, nullptr, nullptr, 0);
}
HRESULT __stdcall ChainPresent9(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD) {
    ++g_chainPresents9;
    return S_PRESENT_OCCLUDED;
}

// The same for a backend with a hook of its own on Present: the overlay never goes in, and it is asked about each frame.
void TestOwnPresents9() {
    std::printf("-- a Direct3D 9 backend's own hook on Present\n");
    if (uht::test::SkippedUnderWine("it has no Direct3D 9 on Direct3D 12")) return;
    Gpu9 game;
    IDirect3DDevice9* const device = game.device.Get();
    uht::view::OwnPresents9();
    CHECK(uht::view::AimMarkerSettled() && uht::view::OverlayRenderer() == uht::view::Renderer::D3D9);
    constexpr int kFrames = 200;
    const auto left = [&] {
        int n = 0;
        for (int i = 0; i < kFrames; ++i) n += uht::view::LeavesOut9(device);
        return n;
    };
    CHECK(left() == 0);
    uht::view::PresentUnsynced(true);
    CHECK(left() > kFrames / 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!uht::view::LeavesOut9(device));
    uht::view::PresentUnsynced(false);
    CHECK(left() == 0);
    CHECK(!uht::view::AimMarkerDraws());
    bool threw = false;
    try {
        uht::view::OwnPresents9();
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
}

// A Direct3D 9 game with vsync on goes on at the headset's pace, and is held to the monitor's again after it.
void TestPresentUnsynced9() {
    std::printf("-- a Direct3D 9 game's vsync\n");
    if (uht::test::SkippedUnderWine("it has no Direct3D 9 on Direct3D 12")) return;
    cameraunlock::hooks::InitializeHooksOrThrow();
    Gpu9 game;
    IDirect3DDevice9* const device = game.device.Get();
    ComPtr<IDirect3DSwapChain9> chain, other;
    CHECK(SUCCEEDED(device->GetSwapChain(0, &chain)));
    D3DPRESENT_PARAMETERS second = game.present;
    CHECK(SUCCEEDED(device->CreateAdditionalSwapChain(&second, &other)));
    uht::view::StartAimMarker(uht::view::Renderer::D3D9, "Direct3D 9");
    auto& overlay = cameraunlock::rendering::detail9::State();
    // Nothing to put it under yet.
    uht::view::PresentUnsynced(true);
    for (int i = 0; i < 6000 && !uht::view::AimMarkerSettled(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(uht::view::AimMarkerDraws());
    overlay.origPresent = &Present9;
    overlay.origSwapChainPresent = &ChainPresent9;
    constexpr int kFrames = 200;
    // How many of a row of frames much faster than any monitor go to it, by either way of presenting.
    const auto shown = [&](IDirect3DSwapChain9* by) {
        g_presents9 = g_chainPresents9 = 0;
        bool well = true;
        for (int i = 0; i < kFrames; ++i)
            well &= SUCCEEDED(by ? overlay.origSwapChainPresent(by, nullptr, nullptr, nullptr, nullptr, 0) : overlay.origPresent(device, nullptr, nullptr, nullptr, nullptr));
        CHECK(well && (by || g_presents9 == g_chainPresents9));
        return g_chainPresents9;
    };
    const auto few = [&](int of) { return of < kFrames / 2; };
    CHECK(shown(nullptr) == kFrames);
    for (int i = 0; i < 2; ++i) uht::view::PresentUnsynced(true);
    CHECK(few(shown(nullptr)) && few(shown(chain.Get())));
    // A window of the game's besides, which is not what the headset shows.
    CHECK(shown(other.Get()) == kFrames);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(shown(nullptr) >= 1);
    {
        // The game hears that its device is lost.
        const uht::test::LostDevice lost(device, uht::test::LostDevice::From::Start);
        CHECK(shown(nullptr) == kFrames);
    }
    uht::view::PresentUnsynced(false);
    CHECK(shown(nullptr) == kFrames && shown(chain.Get()) == kFrames);
    uht::view::PresentUnsynced(true);
    CHECK(few(shown(nullptr)));
    uht::view::PresentUnsynced(false);

    // Both ways a game's frame goes to a headset ask for it, and give it back.
    App app(GetCurrentProcessId());
    ComPtr<IDirect3DSurface9> screen = game.Target(kW, kH);
    uht::headset::Headset headset;
    headset.Show(device, screen.Get(), nullptr, 0);
    CHECK(few(shown(nullptr)));
    headset.Down();
    CHECK(shown(nullptr) == kFrames);

    namespace frames = uht::unity::vr_frames;
    frames::Seen seen{};
    app.Write(1, 1);
    frames::Begin({[] {}, [] {}}, D3D_DRIVER_TYPE_WARP);
    frames::Look(false, false, &seen);
    app.Write(1, 2);
    CHECK(frames::Look(false, false, &seen) == 1);
    ComPtr<IDirect3DTexture9> like;
    CHECK(SUCCEEDED(device->CreateTexture(kW, kH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &like, nullptr)));
    frames::Start(like.Get(), false, false);
    CHECK(SUCCEEDED(device->SetRenderTarget(0, screen.Get())));
    frames::Events()(frames::Flat());
    CHECK(few(shown(nullptr)));
    frames::Events()(frames::End());
    CHECK(shown(nullptr) == kFrames);
}

// How much of the raise a ceiling leaves is for all that is laid out by it, and the Views to come still say all of it.
void TestRaiseThatIsStopped() {
    std::printf("-- a raise that a ceiling stops, in Unity's frames\n");
    namespace frames = uht::unity::vr_frames;
    App app(GetCurrentProcessId());
    frames::Seen seen{};
    std::uint64_t id = 0;
    // The head level and 5 cm down, each eye with 45 degrees to every side, and the panel ahead.
    std::array<float, 33> numbers{0, -0.05f, 0, 0, 0, 0, 1};
    for (const std::size_t eye : {7u, 18u}) numbers[eye + 6] = 1, numbers[eye + 7] = numbers[eye + 10] = -0.785f, numbers[eye + 8] = numbers[eye + 9] = 0.785f;
    numbers[32] = 1;
    const auto look = [&](std::uint32_t mm) {
        app.raiseMm = mm;
        for (int i = 0; i < 100; ++i) {
            app.Write(1, ++id, numbers, kW, kH);
            if (frames::Look(false, false, &seen) == 1) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return seen;
    };
    const auto canvas = [] { return frames::CanvasOnPanel({}, {}, kNoTurn, 1, 1, 1).at.position.y; };
    const auto eyes = [] { return frames::SightOf(false, {}, kNoTurn, 1, 1).at.position.y; };
    const float low = look(0).head.y, onPanel = canvas(), sees = eyes();
    CHECK(seen.raise == 0);
    look(300);
    CHECK(Near(seen.raise, 0.3, 1e-6) && Near(seen.head.y - low, -0.3, 1e-5));
    const float up = canvas() - onPanel;
    CHECK(up > 0.1f && Near(eyes() - sees, 0, 1e-5));
    frames::RaisedBy(0.1f);
    CHECK(Near((canvas() - onPanel) / up, 1.0 / 3, 1e-4) && Near(eyes() - sees, -0.2, 1e-5));
    look(300);
    CHECK(Near(seen.raise, 0.3, 1e-6) && Near((canvas() - onPanel) / up, 1.0 / 3, 1e-4) && Near(eyes() - sees, -0.2, 1e-5));
    frames::RaisedBy(0.3f);
    CHECK(Near(canvas() - onPanel, up, 1e-5));
    look(0);
    CHECK(Near(canvas(), onPanel, 1e-5) && Near(eyes(), sees, 1e-5));
    frames::RaisedBy(0);
}

// What the gates go by to keep a player in a headset off a cutscene's camera follows the headset, up and down.
void TestHeadsetUpIsSaid() {
    std::printf("-- whether a headset is up, for the gates\n");
    App app(GetCurrentProcessId());
    uht::headset::Headset headset;
    const auto look = [&](std::uint32_t flags, bool want) {
        for (int i = 0; i < 100 && headset.Up() != want; ++i) {
            app.Write(flags, static_cast<std::uint64_t>(i) + 1);
            headset.Look(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return headset.Up() == want && uht::vr::gHeadsetUp == want;
    };
    // A Headset of a test before this one may have left it up.
    headset.Look(false);
    CHECK(!headset.Up() && !uht::vr::gHeadsetUp);
    CHECK(look(1, true));
    CHECK(look(0, false));
    CHECK(look(1, true));
    headset.CannotBe("a test");
    headset.Look(true);
    CHECK(!headset.Up() && !uht::vr::gHeadsetUp);
}

// A game that presents without having begun a frame, as while a film hides its world.
void TestKeepsTime() {
    std::printf("-- the headset's time in frames that are not begun\n");
    App app(GetCurrentProcessId());
    uht::headset::Headset headset;
    const auto took = [&](bool begun, bool& up) {
        const auto from = std::chrono::steady_clock::now();
        up = headset.KeepsTime(begun);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    bool up = false;
    for (int id = 1; id < 4; ++id) {
        app.Write(1, static_cast<std::uint64_t>(id));
        CHECK(took(true, up) < 60 && up);
    }
    // Nothing new to draw for: one that was begun has waited already, and one that was not waits, though not for good.
    CHECK(took(true, up) < 60 && up);
    CHECK(took(false, up) >= 90 && up);
    std::thread writes([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        app.Write(1, 9);
    });
    CHECK(took(false, up) >= 10 && up);
    writes.join();
    // VR goes down meanwhile, which the game thread is not there to see.
    app.Write(0, 10);
    took(false, up);
    CHECK(!up);
    CHECK(took(false, up) < 60 && !up);
    app.Write(1, 11);
    took(false, up);
    CHECK(up);
}

HRESULT __stdcall PresentAsAsked1(IDXGISwapChain* swap, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS*) { return PresentAsAsked(swap, sync, flags); }

// `followed`: 3D has its own hooks under the overlay's when VR first comes up.
void TestPresentUnsynced12(bool followed) {
    std::printf("-- a Direct3D 12 game's vsync%s\n", followed ? ", with 3D up" : "");
    uht::view::StartAimMarker(uht::view::Renderer::D3D12, "Direct3D 12");
    auto& overlay = cameraunlock::rendering::detail12::State();
    overlay.origPresent = &PresentAsAsked;
    overlay.origPresent1 = &PresentAsAsked1;
    static const uht::view::Follow12 kNobody{[](ID3D12CommandQueue*, UINT, ID3D12CommandList* const*) {}, [](ID3D12Resource*, ID3D12CommandQueue*) {}};
    const auto both = [&](UINT sync) {
        g_sync = 99;
        const bool passed = overlay.origPresent(nullptr, 2, 0) == DXGI_STATUS_OCCLUDED && g_sync == sync;
        g_sync = 99;
        return passed && overlay.origPresent1(nullptr, 2, 0, nullptr) == DXGI_STATUS_OCCLUDED && g_sync == sync;
    };
    if (followed) uht::view::FollowD3D12(&kNobody);
    CHECK(both(2));
    for (int i = 0; i < 2; ++i) {
        uht::view::PresentUnsynced(true);
        CHECK(both(0));
    }
    // 3D comes and goes meanwhile, and VR with it there.
    for (const uht::view::Follow12* follow : {static_cast<const uht::view::Follow12*>(nullptr), &kNobody, static_cast<const uht::view::Follow12*>(nullptr)}) {
        uht::view::FollowD3D12(follow);
        CHECK(both(0));
        uht::view::PresentUnsynced(false);
        CHECK(both(2));
        uht::view::PresentUnsynced(true);
        CHECK(both(0));
    }
    uht::view::PresentUnsynced(false);
}

// A swap chain of the game's that shows nowhere. Direct3D holds it to its own queue as it does any other.
ComPtr<IDXGISwapChain1> SwapChain(Gpu12& game, ID3D12CommandQueue* queue) {
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = kW;
    desc.Height = kH;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    ComPtr<IDXGISwapChain1> swap;
    uht::test::Must(game.factory->CreateSwapChainForComposition(queue, &desc, nullptr, &swap), "CreateSwapChainForComposition");
    return swap;
}

// Assetto Corsa Rally makes a new swap chain as a level loads, on the queue of Streamline's frame generation.
void TestNewSwapChain12() {
    std::printf("-- a swap chain made anew on another queue\n");
    if (uht::test::SkippedUnderWine("it has no D3D11On12")) return;
    static uht::stereo::SplitD3D12* split;
    static PublisherD3D12* publisher;
    static int cleared = 0;
    static ID3D12CommandQueue* clearedOn = nullptr;
    struct Shows final : uht::stereo::Clears12 {
        bool Clear(ID3D12Resource* next, ID3D12CommandQueue* on) override {
            publisher->Clear(next, on);
            clearedOn = on;
            ++cleared;
            return true;
        }
        void ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn) override { publisher->ClearEyes(eyes, state, drawnOn); }
    } shows;
    static constexpr uht::view::Follow12 kFollow{
        [](ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) { split->Submitted(queue, count, lists); },
        [](ID3D12Resource* next, ID3D12CommandQueue* queue) { split->Presented(next, queue); }};
    Gpu12 game;
    ComPtr<ID3D12CommandQueue> other;
    const D3D12_COMMAND_QUEUE_DESC direct{};
    uht::test::Must(game.device->CreateCommandQueue(&direct, IID_PPV_ARGS(&other)), "CreateCommandQueue");
    ViewReader view{NoProcess(3)};
    PublisherD3D12 publishes(game.device.Get(), game.queue.Get(), view);
    publisher = &publishes;
    CHECK(MH_Initialize() == MH_OK);
    auto splits = std::make_unique<uht::stereo::SplitD3D12>(shows);
    split = splits.get();
    const auto eyes = game.Texture(Image(kW * 2, kH, kGrey), D3D12_RESOURCE_STATE_RENDER_TARGET);
    split->Watch(eyes.Get());

    auto& overlay = cameraunlock::rendering::detail12::State();
    // Even a nonblocking Present can stall on a runner without a compositor.
    // Simulate an occluded window while clearing real back buffers on both queues.
    overlay.origPresent = &PresentAsAsked;
    overlay.origPresent1 = &PresentAsAsked1;
    uht::view::FollowD3D12(&kFollow);
    // As the overlay is when it has built itself on a swap chain. `queue` is null while it looks for its queue.
    const auto built = [&](IDXGISwapChain1* swap, ID3D12CommandQueue* queue) {
        overlay.swap = swap;
        overlay.frames.assign(2, {});
        for (UINT i = 0; i < 2; ++i) {
            ComPtr<ID3D12Resource> back;
            uht::test::Must(swap->GetBuffer(i, IID_PPV_ARGS(&back)), "GetBuffer");
            overlay.frames[i].backBuffer = back.Get();
        }
        overlay.queue = queue;
        overlay.initialized = true;
    };
    const auto present = [&](IDXGISwapChain1* swap) {
        ComPtr<IDXGISwapChain3> three;
        uht::test::Must(swap->QueryInterface(IID_PPV_ARGS(&three)), "IDXGISwapChain3");
        // Composed only once the queue is known.
        if (ID3D12CommandQueue* const queue = overlay.queue) split->Presenting(game.device.Get(), queue, overlay.frames[three->GetCurrentBackBufferIndex()].backBuffer);
        uht::test::Must(overlay.origPresent(swap, 0, 0), "Present");
        CHECK(game.Complaints() == 0 && game.device->GetDeviceRemovedReason() == S_OK);
        return split->Ready();
    };
    const auto first = SwapChain(game, game.queue.Get());
    built(first.Get(), game.queue.Get());
    std::printf("   first swap chain ready\n");
    CHECK(!present(first.Get()) && present(first.Get()) && present(first.Get()) && cleared == 2 && clearedOn == game.queue.Get());
    const auto second = SwapChain(game, other.Get());
    built(second.Get(), nullptr);
    std::printf("   second swap chain ready\n");
    for (int i = 0; i < 3; ++i) CHECK(!present(second.Get()));
    CHECK(cleared == 2);
    // What shows the pictures is still the one made for the first queue.
    overlay.queue = other.Get();
    CHECK(present(second.Get()) && present(second.Get()) && cleared == 4 && clearedOn == other.Get());
    std::printf("   cleared %d frames across both queues\n", cleared);
    // As a game waits before it lets go of a swap chain.
    game.Finish();
    game.Finish(other.Get());
    std::printf("   both queues finished\n");

    uht::view::FollowD3D12(nullptr);
    overlay.initialized = false;
    overlay.swap = nullptr;
    overlay.queue = nullptr;
    overlay.frames.clear();
    splits.reset();
    CHECK(MH_Uninitialize() == MH_OK);
}

int g_stoodAside = 0, g_composed = 0;

void TestUnityFrames12() {
    std::printf("-- a Unity game's frames on Direct3D 12\n");
    if (uht::test::SkippedUnderWine("it has no D3D11On12")) return;
    namespace frames = uht::unity::vr_frames;
    Gpu12 game;
    Gpu headset;
    App app(GetCurrentProcessId());
    frames::Seen seen{};
    const auto look = [&](std::uint64_t id) {
        app.Write(1, id);
        return frames::Look(false, false, &seen) == 1 && seen.id == static_cast<std::int64_t>(id);
    };
    frames::Begin({[] { ++g_stoodAside; }, [] { ++g_composed; }});
    // Whether it is written still, or was left behind, shows at its next change.
    CHECK(!look(1) && look(2));
    // Its publisher outlives this, and not the device it is on.
    const struct Down {
        ~Down() { frames::Events()(frames::End()); }
    } down;

    const auto any = game.Texture(Image(2, 2, kRed));
    frames::Start(any.Get(), true, false);
    CHECK(frames::Direct3D12() && g_composed == 1);
    ID3D12Resource* const eyes = frames::MakeEyes12(any.Get(), kW, kH);
    Image pair(kW * 2, kH, kRed);
    pair.Fill(kW, 0, kW * 2, kH, kBlue);
    pair.Set(3, 5, kGreen);
    game.Paint(eyes, pair, D3D12_RESOURCE_STATE_COMMON, false);
    // The swap chain's, each with a HUD of its own.
    ComPtr<ID3D12Resource> screens[3];
    for (int i = 0; i < 3; ++i) screens[i] = game.Texture(Image(kW, kH, {static_cast<unsigned char>(50 * (i + 1)), 0, 0, 255}), D3D12_RESOURCE_STATE_PRESENT);

    const auto present = [&](int screen) { return frames::Present12(game.device.Get(), game.queue.Get(), screens[screen].Get()); };
    const auto drawn = [&](std::uint64_t id) {
        CHECK(look(id));
        frames::Events()(frames::World(eyes, nullptr, false, {}));
    };
    CHECK(!frames::Showing() && !present(0) && g_stoodAside == 0);

    drawn(5);
    CHECK(frames::Showing() && present(1) && g_stoodAside == 1);
    const Shown block;
    const auto open = [&](std::size_t handle) {
        ComPtr<ID3D11Texture2D> picture;
        if (FAILED(headset.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, handle))), IID_PPV_ARGS(&picture))))
            throw std::runtime_error("OpenSharedResource");
        return headset.Read(picture.Get());
    };
    CHECK(block.After(0) && U64(block.at, 48) == 5);
    const Image both = open(24);
    CHECK(both.w == kW * 2 && Same(both.At(3, kH - 6), kGreen) && Same(both.At(kW - 1, 5), kRed) && Same(both.At(kW, 5), kBlue));
    CHECK(Same(open(88).At(9, 9), {100, 0, 0}));

    // The game drew two frames before it presented: the newer goes out, once.
    drawn(6);
    drawn(7);
    CHECK(present(2) && block.After(1) && U64(block.at, 48) == 7);
    CHECK(present(0) && !block.After(2));

    // The extra pixels drawn for a centred lens aren't part of the headset's view.
    app.turnAt = 60 * kDeg;
    app.Write(1, 8);
    app.turnAt.reset();
    const Pose straight{{}, {0, 0, 0, 1}};
    app.Put(52, Eye{straight, {-55 * kDeg, 40 * kDeg, 0.8f, -0.8f}});
    app.Put(96, Eye{straight, {-40 * kDeg, 50 * kDeg, 0.8f, -0.8f}});
    CHECK(frames::Look(false, true, &seen) == 1);
    const auto bodyAt = [](float yaw) { return frames::Body(InUnity(About(1, yaw)), {0, 1, 0}, true); };
    const auto faces = [&](float yaw, float expected) {
        const auto q = bodyAt(yaw);
        return SameTurn({q.x, q.y, q.z, q.w}, About(1, expected));
    };
    frames::Place(0, {}, bodyAt(20), {}, 1);
    CHECK(faces(65, 30) && faces(25, 20));
    frames::Place(0, {}, bodyAt(65), {}, 1);
    CHECK(faces(40, 30));
    const auto driving = frames::Body(InUnity(About(1, 40)), {0, 1, 0}, false);
    CHECK(SameTurn({driving.x, driving.y, driving.z, driving.w}, About(1, 40)));

    // Four times as large as at the hip, and then none.
    CHECK(frames::GlassField(60, false, false, 60) == 0);
    const float field = frames::GlassField(2 * std::atan(std::tan(30 * kDeg) / 4) / kDeg, true, false, 60);
    CHECK(Near(std::tan(field / 2 * kDeg), std::tan(15 * kDeg) / 4, 1e-4) && frames::GlassPixels() >= 256);
    CHECK(frames::GlassField(60, false, false, 60) == 0);

    // A menu.
    frames::Events()(frames::Flat());
    CHECK(faces(40, 40));
    CHECK(present(0) && block.After(2) && U64(block.at, 48) == 0);
    CHECK(Same(open(24).At(9, 9), {50, 0, 0}));

    // The graphics card is three frames behind.
    ComPtr<ID3D12Fence> gate;
    CHECK(SUCCEEDED(game.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate))) && SUCCEEDED(game.queue->Wait(gate.Get(), 1)));
    for (int i = 0; i < 3; ++i) {
        drawn(static_cast<std::uint64_t>(10 + i));
        CHECK(present(i));
    }
    CHECK(U64(block.at, 32) == 3);
    gate->Signal(1);
    for (int i = 0; i < 1000 && U64(block.at, 48) != 12; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(U64(block.at, 48) == 12 && Same(open(88).At(9, 9), {150, 0, 0}) && Same(open(24).At(3, kH - 6), kGreen));

    // The game's scripts lay the HUD out before the frame's first Look, and the eyes are drawn from a newer View: the panel
    // is where the frame before left it, until the frame has gone out.
    const auto is = [&](const Quat& q) {
        const unity::Quaternion want = unity::TurnFromOpenXr({q[0], q[1], q[2], q[3]});
        const auto same = [&](const unity::Quaternion& r) { return SameTurn({r.x, r.y, r.z, r.w}, {want.x, want.y, want.z, want.w}); };
        return same(frames::SightOf(true, {}, kNoTurn, 1, 1).at.rotation) && same(frames::CanvasOnPanel({}, {}, kNoTurn, 1, 1, 1).at.rotation);
    };
    const Quat below = About(0, -30), left = About(1, 50);
    const auto lookAt = [&](bool next, std::uint64_t id, const Quat& panel) {
        app.Write(1, id, panel);
        CHECK(frames::Look(next, false, &seen) == 1 && seen.id == static_cast<std::int64_t>(id));
    };
    const auto goesOut = [&](std::uint64_t id, std::uint64_t hudId) {
        const std::uint64_t shown = U64(block.at, 32);
        frames::Events()(frames::World(eyes, nullptr, false, {}));
        CHECK(present(0) && block.After(shown) && U64(block.at, 48) == id && U64(block.at, 40) == hudId);
    };
    // Glass goes out with its own frame and no other.
    ID3D12Resource* const inGlass = frames::MakeGlass12(any.Get(), 64);
    CHECK(inGlass->GetDesc().Width == 64 && inGlass->GetDesc().Height == 64);
    game.Paint(inGlass, Image(64, 64, {250, 120, 0}), D3D12_RESOURCE_STATE_COMMON, false);
    const auto glassy = [&] {
        const Image i = open(24);
        for (int x = 0; x < i.w; ++x)
            if (Same(i.At(x, kH / 2 - 8), {250, 120, 0}, 3)) return true;
        return false;
    };
    for (const bool through : {true, false}) {
        CHECK(look(through ? 13 : 14));
        const unity::Placed at = frames::Place(0, {}, kNoTurn, {}, 1);
        frames::Place(1, {}, kNoTurn, {}, 1);
        const unity::Vector3 way = unity::Turned(at.rotation, {0, 0, 1});
        if (through) frames::Magnify(inGlass, at.rotation, {way.x * 30, way.y * 30, way.z * 30});
        const std::uint64_t shown = U64(block.at, 32);
        frames::Events()(frames::World(eyes, nullptr, true, {way.x * 30, way.y * 30, way.z * 30}));
        CHECK(present(0) && block.After(shown) && glassy() == through);
    }
    frames::FreeGlass12();
    lookAt(false, 15, below);
    goesOut(15, 14);
    CHECK(is(below));
    lookAt(false, 16, left);
    CHECK(is(below));
    lookAt(true, 17, left);
    CHECK(is(below));
    goesOut(17, 15);
    CHECK(is(left));
    // Two frames that were never handed over: the scripts have laid out the next one's HUD by the last that was.
    lookAt(false, 18, below);
    CHECK(is(left));
    lookAt(true, 19, below);
    lookAt(false, 20, below);
    CHECK(is(left));
    lookAt(false, 21, below);
    CHECK(is(left));
    lookAt(true, 22, below);
    goesOut(22, 17);
    CHECK(is(below));
    // VR was down meanwhile, and the app may know nothing of the View from before.
    app.Write(0, 23, left);
    CHECK(frames::Look(false, false, &seen) == 0);
    lookAt(false, 24, left);
    CHECK(is(left));
    goesOut(24, 24);
    // The frame before had no View with a pose.
    lookAt(false, 0, About(0, 0));
    const std::uint64_t flat = U64(block.at, 32);
    frames::Events()(frames::Flat());
    CHECK(present(0) && block.After(flat));
    lookAt(false, 0, About(0, 0));
    lookAt(true, 25, below);
    CHECK(is(below));
    goesOut(25, 25);

    // VR goes down with a frame on its way, and up again.
    drawn(26);
    frames::Events()(frames::End());
    CHECK(!frames::Showing() && !present(0) && U64(block.at, 24) == 0);
    const std::uint64_t before = U64(block.at, 32);
    drawn(27);
    CHECK(present(1) && g_stoodAside == 2 && block.After(before) && U64(block.at, 48) == 27);

    // A second of new pictures for every frame of the headset, and then of one for eight of them: the glass goes.
    {
        const auto play = [&](std::uint64_t& id, std::uint64_t step, int ms, double seconds, bool through) {
            float across = 0;
            for (const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds); std::chrono::steady_clock::now() < end;) {
                CHECK(look(id += step));
                across = frames::GlassField(through ? 20.0f : 60.0f, through, false, 60);
                frames::Events()(frames::World(eyes, nullptr, false, {}));
                CHECK(present(1));
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            }
            return across;
        };
        std::uint64_t id = 1000;
        play(id, 1, 11, 1.6, false);
        CHECK(play(id, 1, 11, 1.8, true) > 0);
        play(id, 1, 11, 1.6, false);
        float across = 1;
        for (int i = 0; i < 5 && across > 0; ++i) across = play(id, 8, 85, 2.2, true);  // a busy PC may take longer to see it
        CHECK(across == 0);
        CHECK(frames::GlassField(60, false, false, 60) == 0);
    }

    // Pictures of another size: the old ones stay for as long as a frame may still use them.
    eyes->AddRef();
    ID3D12Resource* const larger = frames::MakeEyes12(any.Get(), kW * 2, kH);
    CHECK(larger && larger != eyes && larger->GetDesc().Width == kW * 4);
    frames::Events()(frames::End());
    CHECK((eyes->AddRef(), eyes->Release()) == 2);
    for (int i = 0; i < 60; ++i) present(0);
    CHECK(eyes->Release() == 0);
    CHECK((screens[1].Get()->AddRef(), screens[1].Get()->Release()) == 1);

    // Another thread's frame is never shown: nothing here is locked.
    CHECK(look(23));
    frames::Events()(frames::World(larger, nullptr, false, {}));
    std::thread([&] { present(0); }).join();
    CHECK(!frames::Showing() && frames::Look(false, false, &seen) == -1 && U64(block.at, 24) == 0);
    frames::FreeEyes12();
    CHECK(game.Complaints() == 0 && headset.Complaints() == 0);
}

// The scene's own cameras are off while VR is up, so a game whose frames never come by would show nothing anywhere.
void TestUnseenFrames12() {
    std::printf("-- a Unity game on Direct3D 12 whose Presents the overlay does not see\n");
    if (uht::test::SkippedUnderWine("it has no D3D11On12")) return;
    namespace frames = uht::unity::vr_frames;
    CHECK(MH_Initialize() == MH_OK);
    uht::view::StartAimMarker(uht::view::Renderer::D3D12, "Direct3D 12");
    uht::view::ComposeD3D12Frames([](ID3D12Device*, ID3D12CommandQueue*, ID3D12Resource*, const uht::view::Mark&) { return false; });
    for (int i = 0; i < 6000 && !uht::view::AimMarkerSettled(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(uht::view::AimMarkerDraws());
    Gpu12 game;
    App app(GetCurrentProcessId());
    frames::Seen seen{};
    std::uint64_t id = 0;
    const auto look = [&] {
        app.Write(1, ++id);
        return frames::Look(false, false, &seen);
    };
    look();
    CHECK(look() == 1);
    frames::Begin({[] {}, [] {}});
    const auto any = game.Texture(Image(2, 2, kRed));
    frames::Start(any.Get(), true, false);
    const auto draw = [&](int times) {
        for (int i = 0; i < times; ++i) frames::Events()(frames::Flat());
    };
    const auto screen = game.Texture(Image(kW, kH, kRed), D3D12_RESOURCE_STATE_PRESENT);
    draw(300);
    CHECK(look() == 1 && frames::Present12(game.device.Get(), game.queue.Get(), screen.Get()));
    draw(300);
    CHECK(look() == 1 && frames::Showing());
    draw(1);
    CHECK(look() == -1 && !frames::Showing());
}

void TestUnityFrames11() {
    std::printf("-- a Unity game's frames on Direct3D 11\n");
    namespace frames = uht::unity::vr_frames;
    Gpu game, headset;
    App app(GetCurrentProcessId());
    frames::Seen seen{};
    const auto look = [&](std::uint64_t id) {
        app.Write(1, id);
        const Pose straight{{}, {0, 0, 0, 1}};
        app.Put(24, straight);
        app.Put(52, Eye{straight, {-55 * kDeg, 40 * kDeg, 0.8f, -0.8f}});
        app.Put(96, Eye{straight, {-40 * kDeg, 55 * kDeg, 0.8f, -0.8f}});
        return frames::Look(false, false, &seen) == 1 && seen.id == static_cast<std::int64_t>(id);
    };
    frames::Begin({[] { ++g_stoodAside; }, [] { ++g_composed; }});
    CHECK(!look(1) && look(2));
    if (uht::test::SkippedUnderWine("its Direct3D 11 has no CreateFence and no OpenSharedResource")) return;
    const auto left = game.Texture(Image(kW, kH, kRed)), right = game.Texture(Image(kW, kH, kBlue));
    const auto inGlass = game.Texture(Image(64, 64, {250, 120, 0}));
    const auto screen = game.Texture(Image(kW, kH, {50, 0, 0, 255}));
    ComPtr<ID3D11RenderTargetView> bound;
    CHECK(SUCCEEDED(game.device->CreateRenderTargetView(screen.Get(), nullptr, &bound)));
    game.context->OMSetRenderTargets(1, bound.GetAddressOf(), nullptr);
    frames::Start(left.Get(), true, false);
    CHECK(!frames::Direct3D12());

    std::optional<Shown> block;
    for (const bool through : {false, true, false}) {
        CHECK(look(through ? 6 : 5));
        const unity::Placed at = frames::Place(0, {}, kNoTurn, {}, 1);
        frames::Place(1, {}, kNoTurn, {}, 1);
        const unity::Vector3 way = unity::Turned(at.rotation, {0, 0, 1});
        const unity::Vector3 aim{way.x * 30, way.y * 30, way.z * 30};
        if (through) frames::Magnify(inGlass.Get(), at.rotation, aim);
        const std::uint64_t shown = block ? U64(block->at, 32) : 0;
        frames::Events()(frames::World(left.Get(), right.Get(), true, aim));
        if (!block) block.emplace();
        CHECK(block->After(shown) && U64(block->at, 48) == (through ? 6u : 5u));
        ComPtr<ID3D11Texture2D> picture;
        CHECK(SUCCEEDED(headset.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block->at, 24))), IID_PPV_ARGS(&picture))));
        const Image both = headset.Read(picture.Get());
        std::array<bool, 2> glassy{};
        for (int x = 0; x < both.w; ++x)
            if (Same(both.At(x, kH / 2 - 4), {250, 120, 0}, 3)) glassy[static_cast<std::size_t>(x >= kW)] = true;
        CHECK(glassy[0] == through && glassy[1] == through);
        CHECK(Same(both.At(1, 1), kRed) && Same(both.At(kW * 2 - 2, 1), kBlue));
    }
    frames::Events()(frames::End());
    CHECK(!frames::Showing() && game.Complaints() == 0 && headset.Complaints() == 0);
}

void TestUnityFrames9() {
    std::printf("-- a Unity game's frames on Direct3D 9\n");
    if (uht::test::SkippedUnderWine("it has no Direct3D 9 on Direct3D 12")) return;
    namespace frames = uht::unity::vr_frames;
    cameraunlock::hooks::InitializeHooksOrThrow();
    Gpu9 game(D3DFMT_A8R8G8B8);
    IDirect3DDevice9* const device = game.device.Get();
    Gpu headset;
    App app(GetCurrentProcessId());
    frames::Seen seen{};
    const auto look = [&](std::uint64_t id) {
        app.Write(1, id);
        return frames::Look(false, false, &seen) == 1 && seen.id == static_cast<std::int64_t>(id);
    };
    frames::Begin({[] { ++g_stoodAside; }, [] { ++g_composed; }}, D3D_DRIVER_TYPE_WARP);
    CHECK(!look(1) && look(2));

    const auto onto = [&](IDirect3DSurface9* to, const Image& i) {
        CHECK(SUCCEEDED(device->StretchRect(game.Surface(i).Get(), nullptr, to, nullptr, D3DTEXF_NONE)));
    };
    ComPtr<IDirect3DTexture9> eyes[2];
    const auto makeEyes = [&] {
        for (int eye = 0; eye < 2; ++eye) {
            CHECK(SUCCEEDED(device->CreateTexture(kW, kH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, eyes[eye].ReleaseAndGetAddressOf(), nullptr)));
            Image i(kW, kH, eye ? kBlue : kRed);
            i.Set(3, 5, kGreen);
            ComPtr<IDirect3DSurface9> level;
            eyes[eye]->GetSurfaceLevel(0, &level);
            onto(level.Get(), i);
        }
    };
    makeEyes();
    frames::Start(eyes[0].Get(), true, false);
    CHECK(!frames::Direct3D12() && g_composed == 0);
    // The game's screen, as it is bound where a frame is taken.
    const auto screen = [&](unsigned char red) {
        ComPtr<IDirect3DSurface9> bound;
        device->GetRenderTarget(0, &bound);
        D3DSURFACE_DESC desc;
        bound->GetDesc(&desc);
        onto(bound.Get(), Image(static_cast<int>(desc.Width), static_cast<int>(desc.Height), {red, 0, 0, 255}));
    };
    const auto drawn = [&](std::uint64_t id, unsigned char red) {
        CHECK(look(id));
        screen(red);
        frames::Events()(frames::World(eyes[0].Get(), eyes[1].Get(), false, {}));
    };

    // A frame is out with the next, with the screen and the View that were its own.
    drawn(5, 50);
    CHECK(frames::Showing() && g_stoodAside == 1);
    const Shown block;
    CHECK(U64(block.at, 32) == 0);
    const auto open = [&](std::size_t handle) {
        ComPtr<ID3D11Texture2D> picture;
        if (FAILED(headset.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, handle))), IID_PPV_ARGS(&picture))))
            throw std::runtime_error("OpenSharedResource");
        return headset.Read(picture.Get());
    };
    drawn(6, 100);
    CHECK(block.After(0) && U64(block.at, 48) == 5);
    const Image both = open(24);
    CHECK(both.w == kW * 2 && Same(both.At(3, kH - 6), kGreen) && Same(both.At(kW - 1, 5), kRed) && Same(both.At(kW, 5), kBlue));
    CHECK(Same(open(88).At(9, 9), {50, 0, 0}));

    // A menu.
    screen(150);
    frames::Events()(frames::Flat());
    CHECK(block.After(1) && U64(block.at, 48) == 6 && Same(open(88).At(9, 9), {100, 0, 0}));
    screen(150);
    frames::Events()(frames::Flat());
    CHECK(block.After(2) && U64(block.at, 48) == 0 && Same(open(24).At(9, 9), {150, 0, 0}));

    // Glass, which comes with its own frame, a call late, and with no other.
    ComPtr<IDirect3DTexture9> inGlass;
    CHECK(SUCCEEDED(device->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &inGlass, nullptr)));
    ComPtr<IDirect3DSurface9> inside;
    inGlass->GetSurfaceLevel(0, &inside);
    onto(inside.Get(), Image(64, 64, {250, 120, 0}));
    const auto glassy = [&] {
        const Image i = open(24);
        for (int x = 0; x < i.w; ++x)
            if (Same(i.At(x, kH / 2 - 8), {250, 120, 0}, 3)) return true;
        return false;
    };
    CHECK(look(20));
    const unity::Placed left = frames::Place(0, {}, kNoTurn, {}, 1);
    frames::Place(1, {}, kNoTurn, {}, 1);
    const unity::Vector3 ahead = unity::Turned(left.rotation, {0, 0, 1});
    frames::Magnify(inGlass.Get(), left.rotation, {ahead.x * 30, ahead.y * 30, ahead.z * 30});
    screen(50);
    std::uint64_t shown = U64(block.at, 32);
    frames::Events()(frames::World(eyes[0].Get(), eyes[1].Get(), true, {ahead.x * 30, ahead.y * 30, ahead.z * 30}));
    CHECK(block.After(shown) && !glassy());
    shown = U64(block.at, 32);
    drawn(21, 50);
    CHECK(block.After(shown) && U64(block.at, 48) == 20 && glassy());
    shown = U64(block.at, 32);
    drawn(22, 50);
    CHECK(block.After(shown) && U64(block.at, 48) == 21 && !glassy());
    inside.Reset();
    inGlass.Reset();
    shown = U64(block.at, 32);
    screen(150);
    frames::Events()(frames::Flat());
    CHECK(block.After(shown) && U64(block.at, 48) == 22);

    // While the device is lost nothing goes out, and it is no failure.
    shown = U64(block.at, 32);
    drawn(23, 50);
    CHECK(block.After(shown));
    shown = U64(block.at, 32);
    for (const auto from : {uht::test::LostDevice::From::Start, uht::test::LostDevice::From::Read}) {
        {
            const uht::test::LostDevice lost(device, from);
            drawn(24, 50);
        }
        CHECK(U64(block.at, 32) == shown && look(25));
    }

    // The game's Reset fails while anything of ours is left in video memory.
    for (ComPtr<IDirect3DTexture9>& eye : eyes) eye.Reset();
    CHECK(SUCCEEDED(device->Reset(&game.present)));
    CHECK(!frames::Showing());
    const std::uint64_t before = U64(block.at, 32);
    makeEyes();
    drawn(10, 100);
    drawn(11, 50);
    CHECK(frames::Showing() && g_stoodAside == 2);
    CHECK(block.After(before) && U64(block.at, 48) == 10);

    // The HUD's cover would not be known.
    CHECK(SUCCEEDED(device->SetRenderTarget(0, game.Target(kW, kH, D3DFMT_X8R8G8B8).Get())));
    drawn(12, 50);
    CHECK(!frames::Showing() && frames::Look(false, false, &seen) == -1);
}

}  // namespace

int main(int argc, char** argv) {
    using uht::test::Run;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::strcmp(argv[1], "d3d12-unseen") == 0) {
        Run("TestUnseenFrames12", TestUnseenFrames12);
        return uht::test::Tally();
    }
    if (argc > 1 && std::strcmp(argv[1], "d3d11") == 0) {
        Run("TestUnityFrames11", TestUnityFrames11);
        return uht::test::Tally();
    }
    if (argc > 1 && std::strcmp(argv[1], "d3d9") == 0) {
        Run("TestUnityFrames9", TestUnityFrames9);
        return uht::test::Tally();
    }
    if (argc > 1 && std::strcmp(argv[1], "d3d9-vsync") == 0) {
        Run("TestPresentUnsynced9", TestPresentUnsynced9);
        return uht::test::Tally();
    }
    if (argc > 1 && std::strcmp(argv[1], "d3d9-own") == 0) {
        Run("TestOwnPresents9", TestOwnPresents9);
        return uht::test::Tally();
    }
    if (argc > 1 && std::strcmp(argv[1], "d3d12-moved") == 0) {
        Run("TestNewSwapChain12", TestNewSwapChain12);
        return uht::test::Tally();
    }
    if (argc > 1 && std::strcmp(argv[1], "d3d12") == 0) {
        Run("TestPresentUnsynced12", [&] { TestPresentUnsynced12(argc > 2); });
        if (argc == 2) Run("TestUnityFrames12", TestUnityFrames12);
        return uht::test::Tally();
    }
    Run("TestLevel", TestLevel);
    Run("TestAimDepth", TestAimDepth);
    Run("TestFreeAim", TestFreeAim);
    Run("TestGround", TestGround);
    Run("TestProjection", TestProjection);
    Run("TestRiseAndLean", TestRiseAndLean);
    Run("TestSights", TestSights);
    Run("TestTurnedPanel", TestTurnedPanel);
    Run("TestUnity", TestUnity);
    Run("TestRing", TestRing);
    Run("TestView", TestView);
    Run("TestSizeSettles", TestSizeSettles);
    Run("TestAwait", TestAwait);
    Run("TestBlock", TestBlock);
    Run("TestOtherView", TestOtherView);
    Run("TestCursor", TestCursor);
    Run("TestPictures", TestPictures);
    Run("TestPictures12", TestPictures12);
    Run("TestSplitPublished12", TestSplitPublished12);
    Run("TestHud", TestHud);
    Run("TestZoom", TestZoom);
    Run("TestSlowGlass", TestSlowGlass);
    Run("TestHeadsetBars", TestHeadsetBars);
    Run("TestEyeBehind", TestEyeBehind);
    Run("TestPresentUnsynced", TestPresentUnsynced);
    Run("TestMonitorPace", TestMonitorPace);
    Run("TestHeadsetUpIsSaid", TestHeadsetUpIsSaid);
    Run("TestRaiseThatIsStopped", TestRaiseThatIsStopped);
    Run("TestKeepsTime", TestKeepsTime);
    return uht::test::Tally();
}
