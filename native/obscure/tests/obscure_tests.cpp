// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <string>
#include <utility>

#include <cameraunlock/camera/head_bones.h>

#include "bones.h"
#include "borderless_math.h"
#include "character.h"
#include "flight.h"
#include "check.h"
#include "discover.h"
#include "look.h"
#include "press.h"
#include "torch.h"
#include "remaster.h"
#include "remaster_files.h"
#include "remaster_math.h"
#include "zoe.h"

namespace head_bones = ::cameraunlock::camera::head_bones;

using namespace uht::obscure;
using uht::test::Near;
using uht::Rot;
using uht::Vec3;

namespace {

bool NearV(const V3& a, const V3& b, double t = 1e-9) { return Near(a.x, b.x, t) && Near(a.y, b.y, t) && Near(a.z, b.z, t); }

// A camera as the game's LookAt builds one (CZoeCamera at 590680): up starts
// as world Z, right = forward x up normalised, up = right x forward.
CameraAxes LookAlong(const V3& forward, const V3& eye) {
    const V3 f = forward;
    const V3 c{f.y, -f.x, 0};
    const double n = std::sqrt(c.x * c.x + c.y * c.y);
    const V3 r{c.x / n, c.y / n, 0};
    const V3 u{r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x};
    return {eye, r, u, f};
}

void LookingAlongXIsYawZero() {
    Vec3 eye{};
    Rot rot{};
    ToShared(LookAlong({1, 0, 0}, {10, 20, 30}), 0.1, eye, rot);
    CHECK(Near(rot.yaw, 0) && Near(rot.pitch, 0) && Near(rot.roll, 0));
    CHECK(Near(eye.x, 1) && Near(eye.y, -2) && Near(eye.z, 3));
}

// Looking along world -Y is screen right of looking along +X (right = -Y there).
void TurningTowardsScreenRightIsPositiveYaw() {
    Vec3 eye{};
    Rot rot{};
    ToShared(LookAlong({0, -1, 0}, {}), 1, eye, rot);
    CHECK(Near(rot.yaw, 90, 1e-6));
}

void RoundTrip() {
    const double s = std::sqrt(0.5);
    const CameraAxes c = LookAlong({s, 0, -s}, {5, -7, 2});
    Vec3 eye{};
    Rot rot{};
    ToShared(c, 0.1, eye, rot);
    CHECK(Near(rot.pitch, -45, 1e-6));
    const CameraAxes back = FromShared(eye, rot, 0.1);
    CHECK(NearV(back.forward, c.forward, 1e-9));
    CHECK(NearV(back.right, c.right, 1e-9));
    CHECK(NearV(back.up, c.up, 1e-9));
    CHECK(NearV(back.eye, c.eye, 1e-9));
}

// A made-up skeleton facing world +Y at (40, -25, 2), with its Head bone at
// (3, -2, 150) in skeleton space.
void HeadBoneThroughTheSkeleton() {
    const float world[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 40.0f, -25.0f, 2.0f, 1};
    const float head[3] = {3.0f, -2.0f, 150.0f};
    const character::Pose p = character::FromSkeleton(world, head);
    CHECK(NearV(p.head, {42, -22, 152}, 1e-3));
    CHECK(NearV(p.forward, {0, 1, 0}));
}

// The look's camera matches the game's own LookAt along the same direction.
void LookIsTheGamesLookAt() {
    const double s = std::sqrt(0.5);
    const CameraAxes a = look::At({1, 2, 3}, {std::atan2(1.0, 1.0), std::asin(0.6)});
    const CameraAxes b = LookAlong({0.8 * s, 0.8 * s, 0.6}, {1, 2, 3});
    CHECK(NearV(a.forward, b.forward, 1e-9));
    CHECK(NearV(a.right, b.right, 1e-9));
    CHECK(NearV(a.up, b.up, 1e-9));
    CHECK(NearV(a.eye, b.eye));
}

// Stick right turns the view towards screen right (positive yaw in the shared
// frame); stick up looks up, no further than the limit.
void RightStickTurnsTheLook() {
    const look::Look start = look::Along({0, 1, 0});
    Vec3 eye{};
    Rot before{}, after{};
    ToShared(look::At({}, start), 1, eye, before);
    ToShared(look::At({}, look::Turn(start, 1, 0, 0.2)), 1, eye, after);
    CHECK(Near(after.yaw - before.yaw, look::kTurnDegPerSec * 0.2, 1e-6));
    const look::Look up = look::Turn(start, 0, 1, 0.2);
    CHECK(Near(up.pitch, look::kTurnDegPerSec * 0.2 * look::kRadPerDeg, 1e-9));
    CHECK(Near(look::Turn(start, 0, 1, 10).pitch, look::kPitchLimitDeg * look::kRadPerDeg, 1e-9));
    CHECK(Near(look::Turn(start, 0, -1, 10).pitch, -look::kPitchLimitDeg * look::kRadPerDeg, 1e-9));
}

// A made-up bone (rows of 4): bound a quarter turn about z at (2, -1, 150),
// so its inverse bind is the turn back with (1, 2, -150), and animated to a
// quarter turn about x at (10, 20, 160). The skin matrix is the inverse bind
// times the animated matrix, whose origin works out to (11, 170, 162).
void SkinIsInverseBindTimesAnimated() {
    const float invBind[16] = {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1, 2, -150, 1};
    const float animated[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 10, 20, 160, 1};
    const float skinOrigin[3] = {11, 170, 162};
    for (int c = 0; c < 3; ++c) {
        double t = animated[12 + c];
        for (int k = 0; k < 3; ++k) t += invBind[12 + k] * animated[4 * k + c];
        CHECK(Near(t, skinOrigin[c], 1e-2));
    }
    float skin[16];
    character::Collapse(skin, animated + 12);
    // Any bind-space vertex lands on the head's origin.
    const float v[4] = {-160.0f, 7.0f, 3.0f, 1};
    for (int c = 0; c < 3; ++c) {
        double out = 0;
        for (int k = 0; k < 4; ++k) out += v[k] * skin[4 * k + c];
        CHECK(Near(out, animated[12 + c], 1e-5));
    }
}

// Head yaw to screen right turns a beam along +X towards -Y, by the multiplier.
void TorchTurnsByTheMultiplier() {
    const V3 ahead{1, 0, 0};
    CHECK(NearV(torch::Turned(ahead, {}, 1.5, true), ahead, 1e-9));
    uht::pose::HeadPose yaw;
    yaw.yaw = 20;
    const double a = 30 * look::kRadPerDeg;
    CHECK(NearV(torch::Turned(ahead, yaw, 1.5, true), {std::cos(a), -std::sin(a), 0}, 1e-9));
    uht::pose::HeadPose up;
    up.pitch = 10;
    up.x = 0.3f;
    CHECK(NearV(torch::Turned(ahead, up, 1.5, true), {std::cos(15 * look::kRadPerDeg), 0, std::sin(15 * look::kRadPerDeg)}, 1e-9));
    // A beam raised 30 degrees: a world-space yaw turns it about world Z and
    // keeps its rise, a camera-space yaw turns it about the beam's own up.
    const double p = 30 * look::kRadPerDeg;
    const V3 raised{std::cos(p), 0, std::sin(p)};
    CHECK(NearV(torch::Turned(raised, yaw, 1.5, true), {std::cos(p) * std::cos(a), -std::cos(p) * std::sin(a), std::sin(p)}, 1e-9));
    CHECK(NearV(torch::Turned(raised, yaw, 1.5, false), {std::cos(a) * std::cos(p), -std::sin(a), std::cos(a) * std::sin(p)}, 1e-9));
}

// The flight takes kSeconds each way, slow at the ends, and turns round where it is.
void FlightGoesAndComesBack() {
    flight::Flight f;
    CHECK(f.Home() && Near(f.Share(), 0));
    for (int i = 0; i < 12; ++i) f.Advance(true, flight::kSeconds / 24);
    CHECK(Near(f.Share(), 0.5, 1e-9));
    // A long frame moves it no further than kLongestStep does.
    f.Advance(true, 1.0);
    const double at = 0.5 + flight::kLongestStep / flight::kSeconds;
    CHECK(Near(f.Share(), at * at * (3 - 2 * at), 1e-9));
    for (int i = 0; i < 100; ++i) f.Advance(true, 0.02);
    CHECK(Near(f.Share(), 1));
    for (int i = 0; i < 100; ++i) f.Advance(false, 0.02);
    CHECK(f.Home());
}

// Halfway between two cameras the eye is halfway and the facing is turned half the way.
void CamerasBetween() {
    const CameraAxes a = look::At({0, 0, 0}, {0, 0});
    const CameraAxes b = look::At({10, 20, 30}, {std::atan2(1.0, 0.0), 0});
    const CameraAxes start = flight::Between(a, b, 0), end = flight::Between(a, b, 1), mid = flight::Between(a, b, 0.5);
    CHECK(NearV(start.forward, a.forward, 1e-9) && NearV(start.right, a.right, 1e-9) && NearV(start.up, a.up, 1e-9));
    CHECK(NearV(end.forward, b.forward, 1e-9) && NearV(end.right, b.right, 1e-9) && NearV(end.eye, b.eye, 1e-9));
    const double s = std::sqrt(0.5);
    CHECK(NearV(mid.forward, {s, s, 0}, 1e-9));
    CHECK(NearV(mid.up, {0, 0, 1}, 1e-9));
    CHECK(NearV(mid.eye, {5, 10, 15}, 1e-9));
    const flight::Window w = flight::Between(flight::Window{-1, 0}, flight::Window{-0.5, 0.5}, 0.5);
    CHECK(Near(w.left, -0.75) && Near(w.right, 0.25));
}

// A turn about a joint keeps the joint where it is and swings the rest round it,
// in the skeleton's space however the skeleton stands in the world.
void TurnAboutAJoint() {
    // The skeleton faces world +Y (its X axis along world Y), standing at (100, 200, 0).
    const float world[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 100, 200, 0, 1};
    // 60 degrees of yaw to the right in the shared frame: from world +Y towards world +X.
    const auto turn = head_bones::WorldTurn(0, 60, 0, 0, 1.0);
    const V3 joint{0, 0, 160};
    const bones::M4 m = bones::TurnAbout(turn, world, joint);
    CHECK(NearV(bones::Apply(joint, m), joint, 1e-9));
    // 10 ahead of the joint (skeleton X, world +Y) swings towards the world's
    // +X: the skeleton's -Y, since its Y is world -X.
    const double r = 60 * look::kRadPerDeg;
    CHECK(NearV(bones::Apply({10, 0, 160}, m), {10 * std::cos(r), -10 * std::sin(r), 160}, 1e-9));
}

// In first person the body is drawn turned from the game's facing to the
// look, about the skeleton's origin, and the eyes sit on the head as drawn.
void BodyIsDrawnFacingTheLook() {
    // Facing world +Y from (100, 200, 0); the look is along world +X, a right turn.
    const float world[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 100, 200, 0, 1};
    const V3 facing{0, 1, 0};
    const look::Look l{0, 0.3};
    const double by = look::YawFrom(facing, l);
    CHECK(Near(by, -90 * look::kRadPerDeg, 1e-12));
    // As view.cpp's HeadTurn builds the body turn.
    const auto turn = cameraunlock::unreal::QuatFromEulerDeg(0, -by / look::kRadPerDeg, 0);
    const bones::M4 m = bones::TurnAbout(turn, world, {0, 0, 0});
    const auto toWorld = [&](const V3& p) {
        return V3{p.x * world[0] + p.y * world[4] + p.z * world[8] + world[12], p.x * world[1] + p.y * world[5] + p.z * world[9] + world[13],
                  p.x * world[2] + p.y * world[6] + p.z * world[10] + world[14]};
    };
    // The skeleton's forward (its X) is drawn along the look.
    const V3 o = toWorld(bones::Apply({0, 0, 0}, m)), ahead = toWorld(bones::Apply({10, 0, 0}, m));
    CHECK(NearV(o, {100, 200, 0}, 1e-9));
    CHECK(NearV({ahead.x - o.x, ahead.y - o.y, ahead.z - o.z}, {10 * std::cos(l.yaw), 10 * std::sin(l.yaw), 0}, 1e-9));
    // A head a little ahead of the origin and up is drawn where the eye's turn puts it.
    const V3 head{4, 1, 160};
    CHECK(NearV(toWorld(bones::Apply(head, m)), look::TurnAboutUp(toWorld(head), {100, 200, 0}, by), 1e-9));
    // The yaw between the facing and the look takes the short way round.
    CHECK(Near(look::YawFrom({-1, 0, 0}, {-170 * look::kRadPerDeg, 0}), 10 * look::kRadPerDeg, 1e-12));
}

// The neck takes its share about the neck; the head the rest about where the neck left it.
void NeckCarriesTheHead() {
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const auto turn = head_bones::WorldTurn(0, 0, 40, 0, 1.0);
    const bones::NeckAndHead t = bones::Turns(turn, world, {0, 0, 150}, {0, 0, 160});
    CHECK(NearV(bones::Apply({0, 0, 150}, t.neck), {0, 0, 150}, 1e-9));
    const double a = 40 * head_bones::kNeckShare * look::kRadPerDeg;
    const V3 headAt{-10 * std::sin(a), 0, 150 + 10 * std::cos(a)};
    CHECK(NearV(bones::Apply({0, 0, 160}, t.head), headAt, 1e-9));
    // A point ahead of the head is pitched up by the whole turn about the moved head.
    const double all = 40 * look::kRadPerDeg;
    const V3 ahead = bones::Apply({10, 0, 160}, t.head);
    CHECK(NearV(ahead, {headAt.x + 10 * std::cos(all), 0, headAt.z + 10 * std::sin(all)}, 1e-9));
}

// A world direction turned by `turn`, through the shared frame as the game's vectors are.
V3 TurnedInWorld(const cameraunlock::unreal::FQuat4d& turn, const V3& d) {
    return FromSharedDir(cameraunlock::unreal::QuatRotateVec(turn, ToSharedDir(d)));
}

// On a skeleton tilted in the world, a turn about a joint is the world turn
// seen from the skeleton: out to the world, turned about the joint, and back.
void TurnAboutAJointOnATiltedSkeleton() {
    const CameraAxes axes = look::At({}, {0.4, 0.6});
    const V3 rows[3] = {axes.forward, axes.right, axes.up};
    const V3 at{30, -40, 5};
    float world[16] = {};
    for (int i = 0; i < 3; ++i) {
        world[i * 4 + 0] = static_cast<float>(rows[i].x);
        world[i * 4 + 1] = static_cast<float>(rows[i].y);
        world[i * 4 + 2] = static_cast<float>(rows[i].z);
    }
    world[12] = static_cast<float>(at.x), world[13] = static_cast<float>(at.y), world[14] = static_cast<float>(at.z), world[15] = 1;
    // The rows as the floats hold them, so the reference uses the same skeleton.
    V3 r[3];
    for (int i = 0; i < 3; ++i) r[i] = {world[i * 4], world[i * 4 + 1], world[i * 4 + 2]};
    const auto toWorld = [&](const V3& p) {
        return V3{p.x * r[0].x + p.y * r[1].x + p.z * r[2].x + at.x, p.x * r[0].y + p.y * r[1].y + p.z * r[2].y + at.y,
                  p.x * r[0].z + p.y * r[1].z + p.z * r[2].z + at.z};
    };
    const auto turn = head_bones::WorldTurn(30, 40, -25, 15, 1.0);
    const V3 joint{2, -3, 150}, p{12, 4, 158};
    const V3 J = toWorld(joint), P = toWorld(p);
    const V3 d = TurnedInWorld(turn, {P.x - J.x, P.y - J.y, P.z - J.z});
    const V3 out = toWorld(bones::Apply(p, bones::TurnAbout(turn, world, joint)));
    CHECK(NearV(out, {J.x + d.x, J.y + d.y, J.z + d.z}, 1e-4));
}

// What hangs from the head bone is placed from the bone's matrix. Turned as the
// skinning turns the head, it carries the hair where the head's own vertices
// go; shrunk, it draws the hair at the bone.
void HairTurnsWithTheSkinnedHead() {
    const CameraAxes axes = look::At({}, {0.4, 0.6});
    const V3 rows[3] = {axes.forward, axes.right, axes.up};
    const double scales[3] = {1.2, 0.9, 1.1};
    float world[16] = {};
    for (int i = 0; i < 3; ++i) {
        world[i * 4 + 0] = static_cast<float>(rows[i].x * scales[i]);
        world[i * 4 + 1] = static_cast<float>(rows[i].y * scales[i]);
        world[i * 4 + 2] = static_cast<float>(rows[i].z * scales[i]);
    }
    world[12] = 30, world[13] = -40, world[14] = 5, world[15] = 1;
    const auto toWorld = [&](const V3& p) {
        return V3{p.x * world[0] + p.y * world[4] + p.z * world[8] + world[12],
                  p.x * world[1] + p.y * world[5] + p.z * world[9] + world[13],
                  p.x * world[2] + p.y * world[6] + p.z * world[10] + world[14]};
    };
    const auto turn = head_bones::WorldTurn(30, 40, -25, 15, 1.0);
    const V3 neck{2, -3, 150}, head{2, -1, 160};
    const bones::NeckAndHead t = bones::Turns(turn, world, neck, head);

    float bone[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, static_cast<float>(head.x), static_cast<float>(head.y),
                      static_cast<float>(head.z), 1};
    float game[16];
    std::memcpy(game, bone, sizeof(game));
    const V3 hung{3, -2, 7};
    const auto placed = [&] {
        return V3{hung.x * bone[0] + hung.y * bone[4] + hung.z * bone[8] + bone[12],
                  hung.x * bone[1] + hung.y * bone[5] + hung.z * bone[9] + bone[13],
                  hung.x * bone[2] + hung.y * bone[6] + hung.z * bone[10] + bone[14]};
    };
    const V3 skinned = toWorld(bones::Apply(placed(), t.head));

    bones::Skins heads;
    heads.TurnMatrix(bone, t.head);
    CHECK(NearV(toWorld(placed()), skinned, 1e-3));
    heads.Restore();
    CHECK(std::memcmp(bone, game, sizeof(game)) == 0);

    heads.Shrink(bone);
    CHECK(NearV(placed(), head, 0.01));
    heads.Restore();
    CHECK(std::memcmp(bone, game, sizeof(game)) == 0);
}

// With yaw, pitch and roll together, a point ahead of the head still turns by
// the whole turn about where the neck carried the head.
void NeckAndHeadTakeTheWholeTurn() {
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const auto turn = head_bones::WorldTurn(0, 50, 30, -20, 1.0);
    const V3 neck{0, 0, 150}, head{1, 0, 160}, p{11, 2, 163};
    const bones::NeckAndHead t = bones::Turns(turn, world, neck, head);
    const V3 h = bones::Apply(head, t.neck);
    const V3 hd = TurnedInWorld(::cameraunlock::unreal::QuatScaleTurn(turn, head_bones::kNeckShare), {head.x - neck.x, head.y - neck.y, head.z - neck.z});
    CHECK(NearV(h, {neck.x + hd.x, neck.y + hd.y, neck.z + hd.z}, 1e-9));
    const V3 pd = TurnedInWorld(turn, {p.x - head.x, p.y - head.y, p.z - head.z});
    CHECK(NearV(bones::Apply(p, t.head), {h.x + pd.x, h.y + pd.y, h.z + pd.z}, 1e-9));
}

// The mouse turns the look the way the right stick does: right is a right turn, down looks down.
void MouseTurnsTheLook() {
    const look::Look start = look::Along({1, 0, 0});
    Vec3 eye{};
    Rot before{}, after{};
    ToShared(look::At({}, start), 1, eye, before);
    ToShared(look::At({}, look::TurnByMouse(start, 100, 0)), 1, eye, after);
    CHECK(Near(after.yaw - before.yaw, 100 * look::kMouseDegPerCount, 1e-6));
    CHECK(look::TurnByMouse(start, 0, 100).pitch < 0);
}

}  // namespace

// The 2D column is the game's own fullscreen 4:3 rect (5AB420): centred, as
// tall as the screen; a screen no wider than 4:3 keeps its whole width.
void TwoDColumnIsCentred43() {
    const remaster::Column wide = remaster::Centred43(3840, 1440);
    CHECK(wide.width == 1920 && wide.left == 960);
    const remaster::Column square = remaster::Centred43(1280, 1024);
    CHECK(square.width == 1280 && square.left == 0);
}

// The 2D area the game lays out from, at 16:9, 21:9 and 32:9 and no wider
// than 4:3. The menus place an item at x / 640 of the 2D width (534210) and
// draw it from the area's left edge, so every x from 0 to 640 has to land on
// the screen, centred; at 32:9 the whole width put items 1600 px past the right edge.
void TwoDAreaKeepsMenusOnScreen() {
    struct Case {
        int width, height, left, column;
    };
    for (const Case c : {Case{1920, 1080, 240, 1440}, Case{2560, 1440, 320, 1920}, Case{3440, 1440, 760, 1920},
                         Case{5120, 1440, 1600, 1920}, Case{7680, 1440, 2880, 1920}, Case{1600, 1200, 0, 1600},
                         Case{1280, 1024, 0, 1280}}) {
        const remaster::Area whole{0, c.width, c.height};
        const remaster::Area a = remaster::Column43(whole);
        CHECK(a.left == c.left && a.width == c.column && a.height == c.height);
        for (int x = 0; x <= 640; x += 32) {
            const int drawn = a.left + x * a.width / 640;
            CHECK(drawn >= 0 && drawn <= c.width);
        }
        CHECK(a.left + a.width / 2 == c.width / 2);
    }
}

// A split-screen half wider than 4:3 gives its HUD the 4:3 column of the half;
// a narrower half keeps its whole width.
void SplitHalvesTakeTheirColumn() {
    const remaster::Area right = remaster::Column43({2560, 2560, 1440});
    CHECK(right.left == 2880 && right.width == 1920);
    const remaster::Area half169 = remaster::Column43({960, 960, 1080});
    CHECK(half169.left == 960 && half169.width == 960);
}

// Only a fill from the 2D area's left edge to its right one covers the screen.
void FadesCoverTheArea() {
    CHECK(remaster::CoversArea(0, 1920, 1920));
    CHECK(remaster::CoversArea(1920, 0, 1920));
    CHECK(remaster::CoversArea(-5, 2000, 1920));
    CHECK(!remaster::CoversArea(0, 1919, 1920));
    CHECK(!remaster::CoversArea(1, 1920, 1920));
}

// Hor+: the game's y stays, and x grows so the middle 4:3 column shows what
// the game's x showed across a 4:3 screen, whether or not the game's pair is
// itself 4:3 (several of its fixed pairs are not, e.g. 83.1 x 77.3 degrees).
// At 4:3 and at 5:4, where the column is the whole screen, it is the game's own
// x; at 16:9, 21:9 and 32:9 the whole width's tangent is the column's times
// the screen's width over the column's.
void LevelIsHorPlus() {
    for (const double x : {1.2, 83.1 * 3.14159265358979 / 180, 0.3}) {
        for (const auto& [w, h] : {std::pair{1600, 1200}, std::pair{1280, 1024}}) {
            const remaster::Area column = remaster::Column43({0, w, h});
            CHECK(Near(remaster::WideX(static_cast<float>(x), static_cast<double>(w) / column.width), x, 1e-6));
        }
        for (const auto& [w, h] : {std::pair{1920, 1080}, std::pair{3440, 1440}, std::pair{5120, 1440}}) {
            const remaster::Area column = remaster::Column43({0, w, h});
            const float wide = remaster::WideX(static_cast<float>(x), static_cast<double>(w) / column.width);
            CHECK(wide > x);
            CHECK(Near(std::tan(wide / 2.0) / std::tan(x / 2), static_cast<double>(w) / column.width, 1e-5));
        }
    }
}

// The game's own x is found from a widened one: on the camera it was written
// to first, so two cameras sharing a widened value each get their own back,
// then on any camera, for a pair copied to another camera; an x never widened
// is the game's already.
void SetScreenGetsTheGamesX() {
    remaster::Widened w;
    w.Note(0x1000, 2.5f, 1.2f);
    w.Note(0x2000, 2.5f, 1.3f);
    CHECK(w.GameX(0x1000, 2.5f) == 1.2f);
    CHECK(w.GameX(0x2000, 2.5f) == 1.3f);
    CHECK(w.GameX(0x3000, 2.5f) == 1.2f);
    CHECK(w.GameX(0x1000, 1.2f) == 1.2f);
    w.Note(0x1000, 2.6f, 1.25f);
    CHECK(w.GameX(0x1000, 2.6f) == 1.25f);
    // A new screen shape: the old widened x leads back to the game's, not to itself.
    const float old = remaster::WideX(1.2f, 1920.0 / 1440.0);
    w.Note(0x4000, old, 1.2f);
    CHECK(w.GameX(0x4000, old) == 1.2f);
    CHECK(!remaster::Widened::Same(remaster::WideX(w.GameX(0x4000, old), 5120.0 / 1920.0), remaster::WideX(old, 5120.0 / 1920.0)));
}

remaster::Settings ReadRemaster(const std::string& text) {
    uht::profile::Reader r("schema = 1\n" + text, "test.toml");
    const remaster::Settings s = remaster::Read(r);
    r.Finish();
    return s;
}

bool Throws(const std::string& text) {
    try {
        ReadRemaster(text);
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

// No [remaster] is the remaster as built; enabled = false is the 2004 game.
void RemasterSection() {
    const remaster::Settings none = ReadRemaster("");
    CHECK(none.widescreen && none.anisotropy == 16 && none.fpsLimit == 0 && none.atmosphere && none.overrideFiles);
    const remaster::Settings off = ReadRemaster("[remaster]\nenabled = false\n");
    CHECK(!off.widescreen && off.anisotropy == 0 && off.fpsLimit == 0 && !off.atmosphere && !off.overrideFiles);
    const remaster::Settings some = ReadRemaster("[remaster]\nwidescreen = false\nanisotropy = 4\nfps_limit = 144\n");
    CHECK(!some.widescreen && some.anisotropy == 4 && some.fpsLimit == 144);
    CHECK(Throws("[remaster]\nenabled = false\nanisotropy = 8\n"));
    CHECK(Throws("[remaster]\nenabled = false\natmosphere = true\n"));
    CHECK(!ReadRemaster("[remaster]\natmosphere = false\n").atmosphere);
    CHECK(Throws("[remaster]\nanisotropy = 17\n"));
    CHECK(Throws("[remaster]\nfps_limit = -1\n"));
    CHECK(Throws("[remaster]\nbloom = true\n"));
}

// An override can only land inside its folder.
void OverridePaths() {
    using remaster::files::UnderFolder;
    CHECK(UnderFolder("./textures/wall.tga") == std::string("textures\\wall.tga"));
    CHECK(UnderFolder("data\\x.hvi") == std::string("data\\x.hvi"));
    CHECK(UnderFolder("a/b..c/d.tga") == std::string("a\\b..c\\d.tga"));
    CHECK(!UnderFolder("../x.tga"));
    CHECK(!UnderFolder("a/../../x.tga"));
    CHECK(!UnderFolder("C:/x.tga"));
    CHECK(!UnderFolder("/x.tga"));
    CHECK(!UnderFolder("./"));
}

// A hand at the head (an idle's hand at the neck) is drawn at its elbow, with
// its fingers, in the viewer's own first person; a hand away from the head is not.
void HandAtTheHeadIsDrawnAtTheElbow() {
    found::Found f;
    found::Body b;
    b.boneSize = 0x90;
    b.boneName = 0x0;
    b.boneParent = 0x4;
    b.boneMatrix = 0x8;
    b.boneOrigin = 0x8 + 12 * 4;
    b.boneSkin = 0x48;
    f.body.value = b;
    found::Install(f);
    struct Bone {
        const char* name;
        std::int32_t parent;
        V3 origin;
    };
    const Bone list[] = {{"skeleton", -1, {0, 0, 0}},          {"Neck", 0, {0, 0, 150}},         {"Head", 1, {0, 0, 160}},
                         {"L Forearm", 0, {10, 20, 120}},       {"L Hand", 3, {5, 10, 150}},      {"L Finger0", 4, {4, 9, 152}},
                         {"R Forearm", 0, {0, -30, 110}},       {"R Hand", 6, {0, -30, 90}}};
    constexpr std::size_t kCount = std::size(list);
    alignas(4) std::uint8_t memory[kCount * 0x90]{};
    const auto at = [&](std::size_t i) { return reinterpret_cast<std::uintptr_t>(memory) + i * 0x90; };
    for (std::size_t i = 0; i < kCount; ++i) {
        std::memcpy(reinterpret_cast<void*>(at(i)), &list[i].name, 4);
        std::memcpy(reinterpret_cast<void*>(at(i) + 4), &list[i].parent, 4);
        float* m = character::BoneMatrix(at(i));
        m[0] = m[5] = m[10] = m[15] = 1;
        m[12] = static_cast<float>(list[i].origin.x);
        m[13] = static_cast<float>(list[i].origin.y);
        m[14] = static_cast<float>(list[i].origin.z);
        std::memcpy(character::SkinMatrix(at(i)), m, 16 * sizeof(float));
    }
    character::Pose body;
    body.bones = at(0);
    body.boneCount = static_cast<std::uint32_t>(kCount);
    body.belowNeckBone = at(0);
    body.neckBone = at(1);
    body.headBone = at(2);
    body.forearm[0] = 3;
    body.hand[0] = 4;
    body.forearm[1] = 6;
    body.hand[1] = 7;
    float before[kCount][16];
    for (std::size_t i = 0; i < kCount; ++i) std::memcpy(before[i], character::SkinMatrix(at(i)), sizeof(before[i]));
    {
        bones::Skins skins;
        CHECK(skins.Collapse(body, 30) == 1u);
        for (const std::size_t i : {3u, 4u, 5u}) {
            const float* s = character::SkinMatrix(at(i));
            CHECK(s[0] == 0 && s[5] == 0 && s[10] == 0);
            CHECK(s[12] == 10 && s[13] == 20 && s[14] == 120);
        }
        for (const std::size_t i : {6u, 7u}) CHECK(std::memcmp(character::SkinMatrix(at(i)), before[i], sizeof(before[i])) == 0);
    }
    for (std::size_t i = 0; i < kCount; ++i) CHECK(std::memcmp(character::SkinMatrix(at(i)), before[i], sizeof(before[i])) == 0);
    found::Install({});
}

// The skinning matches a mesh to a player by Skeleton before Of walks the
// bones, so the two name the same skeleton, and Skeleton is there without
// a Head where Of is not.
void SkeletonIsOfsSkeleton() {
    found::Found f;
    f.core.players = 4;
    f.core.playerCharacter = 4;
    found::Body b;
    b.characterSkeleton = 4;
    b.skeletonWorld = 0;
    b.bones = 0x40;
    b.boneCount = 0x44;
    b.boneSize = 0x90;
    b.boneName = 0x0;
    b.boneParent = 0x4;
    b.boneMatrix = 0x8;
    b.boneOrigin = 0x8 + 12 * 4;
    f.body.value = b;
    const auto put = [](std::uintptr_t at, std::uint32_t v) { std::memcpy(reinterpret_cast<void*>(at), &v, 4); };
    const auto addr = [](const void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); };
    alignas(4) std::uint8_t boneMemory[3 * 0x90]{};
    const char* names[] = {"Spine3", "Neck", "Head"};
    for (std::uint32_t i = 0; i < 3; ++i) {
        put(reinterpret_cast<std::uintptr_t>(boneMemory) + i * 0x90, addr(names[i]));
        put(reinterpret_cast<std::uintptr_t>(boneMemory) + i * 0x90 + 4, i - 1);
    }
    alignas(4) std::uint8_t skeleton[0x48]{};
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::memcpy(skeleton, world, sizeof(world));
    put(reinterpret_cast<std::uintptr_t>(skeleton) + 0x40, addr(boneMemory));
    put(reinterpret_cast<std::uintptr_t>(skeleton) + 0x44, 3);
    const std::uint32_t human[2] = {0, addr(skeleton)};
    const std::uint32_t real[2] = {0, addr(human)};
    const std::uint32_t game[3] = {0, addr(real), 0};
    const std::uint32_t gameSlot = addr(game);
    f.core.game = reinterpret_cast<std::uintptr_t>(&gameSlot);
    found::Install(f);
    CHECK(character::Skeleton(0) == reinterpret_cast<std::uintptr_t>(skeleton));
    const auto one = character::Of(0);
    CHECK(one && one->skeleton == character::Skeleton(0));
    CHECK(character::Skeleton(1) == 0 && !character::Of(1));
    names[2] = "Hat";
    put(reinterpret_cast<std::uintptr_t>(boneMemory) + 2 * 0x90, addr(names[2]));
    CHECK(character::Skeleton(0) == reinterpret_cast<std::uintptr_t>(skeleton) && !character::Of(0));
    found::Install({});
}

// The skinning's turn: each of the neck's and head's skin matrices is followed
// by its share of the turn (bones::Turns), worked in double and stored as
// float, and Restore puts the game's back.
void SkinTurnFollowsEachSkinByItsTurn() {
    found::Found f;
    found::Body b;
    b.boneSize = 0x90;
    b.boneOrigin = 0x8 + 12 * 4;
    b.boneMatrix = 0x8;
    b.boneSkin = 0x48;
    b.skeletonWorld = 0;
    f.body.value = b;
    found::Install(f);
    const float world[16] = {0, 1.1f, 0, 0, -0.9f, 0, 0, 0, 0, 0, 1, 0, 30, -40, 5, 1};
    alignas(4) std::uint8_t memory[2 * 0x90]{};
    const auto at = [&](int i) { return reinterpret_cast<std::uintptr_t>(memory) + i * 0x90; };
    const V3 origins[2] = {{2, -3, 150}, {2, -1, 160}};
    for (int i = 0; i < 2; ++i) {
        float* m = character::BoneMatrix(at(i));
        m[0] = m[5] = m[10] = m[15] = 1;
        m[12] = static_cast<float>(origins[i].x);
        m[13] = static_cast<float>(origins[i].y);
        m[14] = static_cast<float>(origins[i].z);
        float* s = character::SkinMatrix(at(i));
        for (int k = 0; k < 16; ++k) s[k] = 0.1f * static_cast<float>(k + 1) + static_cast<float>(i);
    }
    character::Pose body;
    body.skeleton = reinterpret_cast<std::uintptr_t>(world);
    body.neckBone = at(0);
    body.headBone = at(1);
    const auto turn = head_bones::WorldTurn(30, 40, -25, 15, 1.0);
    const bones::NeckAndHead t = bones::Turns(turn, world, origins[0], origins[1]);
    float before[2][16], want[2][16];
    for (int i = 0; i < 2; ++i) {
        std::memcpy(before[i], character::SkinMatrix(at(i)), sizeof(before[i]));
        const bones::M4& m = i == 0 ? t.neck : t.head;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                double v = 0;
                for (int k = 0; k < 4; ++k) v += static_cast<double>(before[i][r * 4 + k]) * m.m[k][c];
                want[i][r * 4 + c] = static_cast<float>(v);
            }
    }
    {
        bones::Skins skins;
        skins.Turn(body, turn);
        for (int i = 0; i < 2; ++i) CHECK(std::memcmp(character::SkinMatrix(at(i)), want[i], sizeof(want[i])) == 0);
    }
    for (int i = 0; i < 2; ++i) CHECK(std::memcmp(character::SkinMatrix(at(i)), before[i], sizeof(before[i])) == 0);
    found::Install({});
}

// ObsCure's present parameters as its CreateDevice (5ACCC0) fills them in
// fullscreen: one back buffer of the mode, discard, auto depth, the default
// refresh rate and interval.
D3DPRESENT_PARAMETERS GameFullscreen() {
    D3DPRESENT_PARAMETERS p{};
    p.BackBufferWidth = 2560;
    p.BackBufferHeight = 1440;
    p.BackBufferFormat = D3DFMT_X8R8G8B8;
    p.BackBufferCount = 1;
    p.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.hDeviceWindow = reinterpret_cast<HWND>(0x1234);
    p.Windowed = FALSE;
    p.EnableAutoDepthStencil = TRUE;
    p.AutoDepthStencilFormat = D3DFMT_D24S8;
    return p;
}

// The window keeps every size and format the game reads; only how it is shown changes.
void WindowedKeepsTheGamesBackBuffer() {
    const D3DPRESENT_PARAMETERS game = GameFullscreen();
    CHECK(borderless::WhyNotWindowed(game) == nullptr);
    D3DPRESENT_PARAMETERS p = game;
    borderless::MakeWindowed(p);
    CHECK(p.Windowed == TRUE && p.FullScreen_RefreshRateInHz == 0 && p.SwapEffect == D3DSWAPEFFECT_COPY && p.BackBufferCount == 1);
    CHECK(p.BackBufferWidth == 2560 && p.BackBufferHeight == 1440 && p.BackBufferFormat == D3DFMT_X8R8G8B8);
    CHECK(p.hDeviceWindow == game.hDeviceWindow && p.EnableAutoDepthStencil == TRUE && p.AutoDepthStencilFormat == D3DFMT_D24S8);
    CHECK(p.PresentationInterval == D3DPRESENT_INTERVAL_DEFAULT);
    D3DPRESENT_PARAMETERS again = p;
    borderless::MakeWindowed(again);
    CHECK(std::memcmp(&again, &p, sizeof(p)) == 0);
    for (const UINT interval : std::initializer_list<UINT>{D3DPRESENT_INTERVAL_TWO, D3DPRESENT_INTERVAL_FOUR}) {
        D3DPRESENT_PARAMETERS q = game;
        q.PresentationInterval = interval;
        q.FullScreen_RefreshRateInHz = 144;
        borderless::MakeWindowed(q);
        CHECK(q.PresentationInterval == D3DPRESENT_INTERVAL_ONE && q.FullScreen_RefreshRateInHz == 0);
    }
    for (const UINT interval : std::initializer_list<UINT>{D3DPRESENT_INTERVAL_ONE, D3DPRESENT_INTERVAL_IMMEDIATE}) {
        D3DPRESENT_PARAMETERS q = game;
        q.PresentationInterval = interval;
        borderless::MakeWindowed(q);
        CHECK(q.PresentationInterval == interval);
    }
    D3DPRESENT_PARAMETERS none = game;
    none.BackBufferCount = 0;
    borderless::MakeWindowed(none);
    CHECK(none.BackBufferCount == 1);
}

// A copy swap chain has one back buffer and no multisampling.
void WindowedRefusesWhatACopyChainCantHave() {
    D3DPRESENT_PARAMETERS ms = GameFullscreen();
    ms.MultiSampleType = D3DMULTISAMPLE_4_SAMPLES;
    CHECK(borderless::WhyNotWindowed(ms) != nullptr);
    D3DPRESENT_PARAMETERS two = GameFullscreen();
    two.BackBufferCount = 2;
    CHECK(borderless::WhyNotWindowed(two) != nullptr);
}

// ObsCure's fullscreen window (546D50, WS_POPUP | WS_CLIPSIBLINGS) keeps its
// style; a window made windowed loses its frame; topmost always goes.
void BorderlessWindowHasNoFrameAndIsNotTopmost() {
    const DWORD game = WS_POPUP | WS_CLIPSIBLINGS | WS_VISIBLE;
    CHECK(borderless::BorderlessStyle(game) == game);
    CHECK(borderless::BorderlessStyle(WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPSIBLINGS) == (WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS));
    CHECK(borderless::BorderlessExStyle(WS_EX_TOPMOST | WS_EX_APPWINDOW) == WS_EX_APPWINDOW);
    CHECK(borderless::BorderlessExStyle(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE) == 0);
}

// The picture keeps its shape: a mode the monitor's size fills it, a smaller
// or narrower one is centred with bars, a larger one is scaled down.
void PictureIsLetterboxed() {
    struct Case {
        LONG cw, ch;
        UINT w, h;
        RECT want;
    };
    for (const Case c : {Case{2560, 1440, 2560, 1440, {0, 0, 2560, 1440}}, Case{5120, 1440, 2560, 1440, {1280, 0, 3840, 1440}},
                         Case{5120, 1440, 5120, 1440, {0, 0, 5120, 1440}}, Case{5120, 1440, 1280, 720, {1280, 0, 3840, 1440}},
                         Case{1920, 1080, 2560, 1440, {0, 0, 1920, 1080}}, Case{2560, 1440, 1024, 768, {320, 0, 2240, 1440}},
                         Case{1920, 1200, 1920, 1080, {0, 60, 1920, 1140}}, Case{3440, 1440, 3840, 1080, {0, 236, 3440, 1204}}}) {
        const RECT r = borderless::Letterbox(c.cw, c.ch, c.w, c.h);
        CHECK(r.left == c.want.left && r.top == c.want.top && r.right == c.want.right && r.bottom == c.want.bottom);
    }
    const RECT minimised = borderless::Letterbox(0, 0, 2560, 1440);
    CHECK(minimised.right - minimised.left == 0 && minimised.bottom - minimised.top == 0);
}

// A mouse button holding an axis its key does not: pressed on the first
// frame only, held for as long as it has been, and a key that holds it already
// keeps it as the game made it.
void MouseHoldsAnAxis() {
    press::Axis a;
    press::HoldToo(a, 0, 16);
    CHECK(a.value == 1000 && a.pressed == 1 && a.released == 0 && a.held == 16);
    press::Axis b;
    press::HoldToo(b, 16, 17);
    CHECK(b.value == 1000 && b.pressed == 0 && b.held == 33);
    press::Axis key{1000, 1, 0, 16};
    press::HoldToo(key, 0, 16);
    CHECK(key.value == 1000 && key.pressed == 1 && key.held == 16);
    // The game let go of it this frame (released set by its key going up)
    // while the mouse still holds it: no release, no new press.
    press::Axis let{0, 0, 1, 0};
    press::HoldToo(let, 40, 16);
    CHECK(let.released == 0 && let.pressed == 0 && let.held == 56);
}

// Each wheel notch is a press of its own: held a frame, let go the next,
// whichever way the wheel turns; a fast spin queues at most three.
void WheelNotchesPressOneFrameEach() {
    press::Notches n;
    CHECK(!n.Step());
    n.Add(1);
    CHECK(n.Step());
    CHECK(!n.Step());
    CHECK(!n.Step());
    n.Add(-2);
    CHECK(n.Step());
    CHECK(!n.Step());
    CHECK(n.Step());
    CHECK(!n.Step());
    n.Add(10);
    int presses = 0;
    for (int i = 0; i < 20; ++i) presses += n.Step();
    CHECK(presses == press::Notches::kMost);
    n.Add(1);
    n.Clear();
    CHECK(!n.Step());
}

// Exclusive fullscreen is taken into the window, a game made windowed is left
// alone, every Reset once in the window stays there, and giving up stops it.
void WhichResetsGoInTheWindow() {
    CHECK(borderless::TakesReset(false, false, FALSE));
    CHECK(!borderless::TakesReset(false, false, TRUE));
    CHECK(borderless::TakesReset(false, true, TRUE));
    CHECK(borderless::TakesReset(false, true, FALSE));
    CHECK(!borderless::TakesReset(true, false, FALSE));
    CHECK(!borderless::TakesReset(true, true, TRUE));
}

// The haze over the whole target is the quad it always drew; over a split
// half it covers that half and reads the copies at the same pixels.
void HazeCoversItsPassOnly() {
    const auto whole = remaster::HazeQuad({0, 0, 1920, 1080}, 1920, 1080);
    CHECK(Near(whole[0].x, -0.5) && Near(whole[0].y, -0.5) && Near(whole[0].u, 0) && Near(whole[0].v, 0));
    CHECK(Near(whole[3].x, 1919.5) && Near(whole[3].y, 1079.5) && Near(whole[3].u, 1) && Near(whole[3].v, 1));

    const auto left = remaster::HazeQuad({0, 0, 960, 1080}, 1920, 1080);
    const auto right = remaster::HazeQuad({960, 0, 960, 1080}, 1920, 1080);
    CHECK(Near(left[0].x, -0.5) && Near(left[1].x, 959.5) && Near(left[0].u, 0) && Near(left[1].u, 0.5));
    CHECK(Near(right[0].x, 959.5) && Near(right[1].x, 1919.5) && Near(right[0].u, 0.5) && Near(right[1].u, 1));
    // The halves meet with no gap and no overlap, and each reads where it draws.
    CHECK(Near(left[1].x, right[0].x) && Near(left[1].u, right[0].u));
    for (const auto& c : right) CHECK(Near((c.x + 0.5) / 1920, c.u) && Near((c.y + 0.5) / 1080, c.v));

    // An odd width: the right half is the wider one, as view.cpp splits it.
    const auto oddRight = remaster::HazeQuad({640, 0, 641, 720}, 1281, 720);
    CHECK(Near(oddRight[1].x, 1280.5) && Near(oddRight[1].u, 1));
}

// When player one's pass has had its haze by the time player two's starts,
// player two's pass draws into our depth again. A first pass with nothing drawn yet keeps the depth the level
// started with, and one whose haze is still owed gets it first.
void EachSplitPassGetsTheHaze() {
    const remaster::PassStart first = remaster::BeforePass(true, false, false);
    CHECK(!first.finishLast && !first.again);
    const remaster::PassStart afterHazed = remaster::BeforePass(false, false, true);
    CHECK(!afterHazed.finishLast && afterHazed.again);
    const remaster::PassStart owed = remaster::BeforePass(true, true, false);
    CHECK(owed.finishLast && owed.again);
    const remaster::PassStart noLevel = remaster::BeforePass(false, false, false);
    CHECK(!noLevel.finishLast && !noLevel.again);
}

int main() {
    uht::test::Run("FlightGoesAndComesBack", [] { FlightGoesAndComesBack(); });
    uht::test::Run("CamerasBetween", [] { CamerasBetween(); });
    uht::test::Run("TurnAboutAJoint", [] { TurnAboutAJoint(); });
    uht::test::Run("NeckCarriesTheHead", [] { NeckCarriesTheHead(); });
    uht::test::Run("BodyIsDrawnFacingTheLook", [] { BodyIsDrawnFacingTheLook(); });
    uht::test::Run("TurnAboutAJointOnATiltedSkeleton", [] { TurnAboutAJointOnATiltedSkeleton(); });
    uht::test::Run("HairTurnsWithTheSkinnedHead", [] { HairTurnsWithTheSkinnedHead(); });
    uht::test::Run("NeckAndHeadTakeTheWholeTurn", [] { NeckAndHeadTakeTheWholeTurn(); });
    uht::test::Run("MouseTurnsTheLook", [] { MouseTurnsTheLook(); });
    uht::test::Run("SkinIsInverseBindTimesAnimated", [] { SkinIsInverseBindTimesAnimated(); });
    uht::test::Run("LookIsTheGamesLookAt", [] { LookIsTheGamesLookAt(); });
    uht::test::Run("RightStickTurnsTheLook", [] { RightStickTurnsTheLook(); });
    uht::test::Run("HeadBoneThroughTheSkeleton", [] { HeadBoneThroughTheSkeleton(); });
    uht::test::Run("LookingAlongXIsYawZero", [] { LookingAlongXIsYawZero(); });
    uht::test::Run("TurningTowardsScreenRightIsPositiveYaw", [] { TurningTowardsScreenRightIsPositiveYaw(); });
    uht::test::Run("RoundTrip", [] { RoundTrip(); });
    uht::test::Run("TorchTurnsByTheMultiplier", [] { TorchTurnsByTheMultiplier(); });
    uht::test::Run("TwoDColumnIsCentred43", [] { TwoDColumnIsCentred43(); });
    uht::test::Run("TwoDAreaKeepsMenusOnScreen", [] { TwoDAreaKeepsMenusOnScreen(); });
    uht::test::Run("SplitHalvesTakeTheirColumn", [] { SplitHalvesTakeTheirColumn(); });
    uht::test::Run("FadesCoverTheArea", [] { FadesCoverTheArea(); });
    uht::test::Run("LevelIsHorPlus", [] { LevelIsHorPlus(); });
    uht::test::Run("SetScreenGetsTheGamesX", [] { SetScreenGetsTheGamesX(); });
    uht::test::Run("RemasterSection", [] { RemasterSection(); });
    uht::test::Run("OverridePaths", [] { OverridePaths(); });
    uht::test::Run("HandAtTheHeadIsDrawnAtTheElbow", [] { HandAtTheHeadIsDrawnAtTheElbow(); });
    uht::test::Run("SkeletonIsOfsSkeleton", [] { SkeletonIsOfsSkeleton(); });
    uht::test::Run("SkinTurnFollowsEachSkinByItsTurn", [] { SkinTurnFollowsEachSkinByItsTurn(); });
    uht::test::Run("WindowedKeepsTheGamesBackBuffer", [] { WindowedKeepsTheGamesBackBuffer(); });
    uht::test::Run("WindowedRefusesWhatACopyChainCantHave", [] { WindowedRefusesWhatACopyChainCantHave(); });
    uht::test::Run("BorderlessWindowHasNoFrameAndIsNotTopmost", [] { BorderlessWindowHasNoFrameAndIsNotTopmost(); });
    uht::test::Run("PictureIsLetterboxed", [] { PictureIsLetterboxed(); });
    uht::test::Run("WhichResetsGoInTheWindow", [] { WhichResetsGoInTheWindow(); });
    uht::test::Run("MouseHoldsAnAxis", [] { MouseHoldsAnAxis(); });
    uht::test::Run("WheelNotchesPressOneFrameEach", [] { WheelNotchesPressOneFrameEach(); });
    uht::test::Run("HazeCoversItsPassOnly", [] { HazeCoversItsPassOnly(); });
    uht::test::Run("EachSplitPassGetsTheHaze", [] { EachSplitPassGetsTheHaze(); });
    return uht::test::Tally();
}
