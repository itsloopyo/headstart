// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <WinSock2.h>
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "aim_hold.h"
#include "aim_marker.h"
#include "ansi_path.h"
#include "anticheat_guard.h"
#include "check.h"
#include "config.h"
#include "hotkeys.h"
#include "game_fov.h"
#include "paths.h"
#include "pose.h"
#include "pose_applier.h"
#include "profile_shared.h"
#include "swoop.h"
#include "trackers.h"
#include "vr/glass_profile.h"
#include "wine.h"

#include <cameraunlock/camera/viewmodel_matrix.h>
#include <cameraunlock/logging/file_log.h>

using namespace uht;
using test::Near;
using test::Throws;

namespace {

#ifdef UHT_DEV_INPUT
constexpr bool kDevBuild = true;
#else
constexpr bool kDevBuild = false;
#endif

void TestPoseComposition() {
    std::printf("-- pose composition\n");
    
    pose::HeadPose turn;
    turn.yaw = 10, turn.pitch = 5, turn.roll = 3;
    const Rot world = pose::ApplyRotation({0, 90, 0}, turn, true);
    CHECK(Near(world.pitch, 5) && Near(world.yaw, 100) && Near(world.roll, -3));

    pose::HeadPose yawOnly;
    yawOnly.yaw = 10;
    const Rot local = pose::ApplyRotation({0, 90, 0}, yawOnly, false);
    CHECK(Near(local.pitch, 0) && Near(local.yaw, 100) && Near(local.roll, 0));
    // Turning about the camera's own up while it looks down tilts the horizon.
    const Rot pitched = pose::ApplyRotation({-45, 0, 0}, yawOnly, false);
    CHECK(std::fabs(pitched.roll) > 1.0);
    CHECK(Near(pose::ApplyRotation({-45, 0, 0}, yawOnly, true).roll, 0));
    // World yaw stops short of straight up or down, and reads 350 as -10.
    pose::HeadPose up;
    up.pitch = 30;
    CHECK(Near(pose::ApplyRotation({75, 0, 0}, up, true).pitch, 89.9));
    CHECK(Near(pose::ApplyRotation({350, 0, 0}, up, true).pitch, 20));
    up.pitch = -30;
    CHECK(Near(pose::ApplyRotation({-75, 0, 0}, up, true).pitch, -89.9));

    pose::HeadPose lean;
    lean.z = -0.1f;
    const auto forward = pose::PositionOffset({0, 90, 0}, lean, false);
    CHECK(std::fabs(forward.x) < 1e-4 && std::fabs(forward.y - 10) < 1e-4 && std::fabs(forward.z) < 1e-4);
    pose::HeadPose sway;
    sway.x = 0.1f;
    const auto left = pose::PositionOffset({0, 0, 0}, sway, false);
    CHECK(std::fabs(left.x) < 1e-4 && std::fabs(left.y + 10) < 1e-4 && std::fabs(left.z) < 1e-4);
    pose::HeadPose rise;
    rise.y = 0.1f;
    CHECK(std::fabs(pose::PositionOffset({30, 40, 0}, rise, false).z) > 8.0);
    // On the horizon a forward lean while looking down stays level, and a
    // rolled view does not turn a sideways lean into a rise.
    CHECK(std::fabs(pose::PositionOffset({-60, 40, 0}, lean, true).z) < 1e-9);
    CHECK(std::fabs(pose::PositionOffset({0, 0, 90}, sway, true).z) < 1e-9);
    CHECK(std::fabs(pose::PositionOffset({-60, 40, 30}, rise, true).z - 10.0) < 1e-4);

    CHECK(pose::EntryEase(0) == 0.0f);
    CHECK(pose::EntryEase(pose::kEntryEaseMs) == 1.0f);
    CHECK(Near(pose::EntryEase(pose::kEntryEaseMs / 2), 0.5));
}

// Where a rotation points the view, and how far apart two such directions are.
cameraunlock::unreal::FVector Axis(const Rot& r, cameraunlock::unreal::FVector along) {
    namespace ue = ::cameraunlock::unreal;
    return ue::QuatRotateVec(ue::QuatFromEulerDeg(r.pitch, r.yaw, r.roll), along);
}
double Apart(const cameraunlock::unreal::FVector& a, const cameraunlock::unreal::FVector& b) {
    const double d = std::clamp(a.X * b.X + a.Y * b.Y + a.Z * b.Z, -1.0, 1.0);
    return std::acos(d) * 180.0 / 3.14159265358979323846;
}
// The angles of a view at `body` yaw and `pitch` up, then turned `twist`
// about its own up, as a camera's axes split into them: Far Cry 2's view.
Rot Twisted(double body, double pitch, double twist) {
    namespace ue = ::cameraunlock::unreal;
    const ue::FQuat4d q = ue::QuatMul(ue::QuatFromEulerDeg(pitch, body, 0), ue::QuatFromEulerDeg(0, twist, 0));
    const ue::FRotator r = ue::QuatToRotator(q);
    return {r.Pitch, r.Yaw, r.Roll};
}

// Where the tests' tracker packets come from.
sockaddr_in LoopbackTracker() {
    sockaddr_in tracker{};
    tracker.sin_family = AF_INET;
    tracker.sin_port = htons(4242);
    tracker.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return tracker;
}

// Hands `receiver` an OpenTrack packet (x, y and z in cm, then yaw, pitch and roll) as one that came in at `nowUs`.
void Deliver(cameraunlock::UdpReceiver& receiver, const double (&packet)[6], const sockaddr_in& tracker, std::int64_t nowUs) {
    cameraunlock::detail::UdpReceiverTestAccess::Deliver(receiver, packet, static_cast<int>(sizeof packet), tracker, nowUs);
}

void TestRotationOnAxes() {
    // On a view with no roll it is ApplyRotation, short of straight up or down.
    double worst = 0;
    for (double pitch : {-85.0, -60.0, -20.0, 0.0, 35.0, 70.0, 88.0})
        for (double yaw : {-170.0, -45.0, 0.0, 90.0, 179.0})
            for (float hp : {-30.0f, -5.0f, 0.0f, 12.0f, 40.0f})
                for (float hy : {-25.0f, 0.0f, 33.0f}) {
                    if (std::fabs(pitch + hp) >= 89.9) continue;
                    pose::HeadPose p;
                    p.pitch = hp, p.yaw = hy, p.roll = 7;
                    const Rot clean{pitch, yaw, 0};
                    const Rot a = pose::ApplyRotation(clean, p, true), b = pose::ApplyRotationOnAxes(clean, p, true);
                    worst = std::max({worst, Apart(Axis(a, {1, 0, 0}), Axis(b, {1, 0, 0})), Apart(Axis(a, {0, 0, 1}), Axis(b, {0, 0, 1}))});
                }
    CHECK(worst < 1e-5);
    // Past straight up the view goes on over, as the head does, and a hair's
    // more head pitch moves it a hair: 75 up and 30 back looks 75 up behind.
    const auto elevation = [](const Rot& r) { return std::asin(Axis(r, {1, 0, 0}).Z) * 180.0 / 3.14159265358979323846; };
    pose::HeadPose up;
    up.pitch = 30;
    const Rot over = pose::ApplyRotationOnAxes({75, 20, 0}, up, true);
    CHECK(Near(elevation(over), 75, 1e-4) && Axis(over, {1, 0, 0}).X < 0 && Axis(over, {0, 0, 1}).Z < 0);
    pose::HeadPose justUnder, justOver;
    justUnder.pitch = 14.9f, justOver.pitch = 15.1f;
    CHECK(Apart(Axis(pose::ApplyRotationOnAxes({75, 20, 0}, justUnder, true), {1, 0, 0}),
                Axis(pose::ApplyRotationOnAxes({75, 20, 0}, justOver, true), {1, 0, 0})) < 0.21);
    up.pitch = -30;
    CHECK(Near(elevation(pose::ApplyRotationOnAxes({-75, 20, 0}, up, true)), -75, 1e-4));

    // Far Cry 2 looking up 85 degrees, its view swaying a degree either way
    // about its own up, with the head tipped 10 down: the angles' yaw swings
    // by over 20 degrees, and adding to the angles threw the two views about
    // three times as far apart as the clean ones (5.9 degrees for 2). On the
    // axes they stay as close as the clean views are.
    pose::HeadPose down;
    down.pitch = -10;
    const Rot left = Twisted(30, 85, -1), right = Twisted(30, 85, 1);
    CHECK(std::fabs(left.yaw - right.yaw) > 20);
    const double cleanApart = Apart(Axis(left, {1, 0, 0}), Axis(right, {1, 0, 0}));
    CHECK(Apart(Axis(pose::ApplyRotation(left, down, true), {1, 0, 0}), Axis(pose::ApplyRotation(right, down, true), {1, 0, 0})) > 2.5 * cleanApart);
    CHECK(Apart(Axis(pose::ApplyRotationOnAxes(left, down, true), {1, 0, 0}), Axis(pose::ApplyRotationOnAxes(right, down, true), {1, 0, 0})) <
          1.01 * cleanApart);
    // The same looking down, with the head tipped up.
    pose::HeadPose rise;
    rise.pitch = 10;
    const Rot belowLeft = Twisted(-120, -85, -1), belowRight = Twisted(-120, -85, 1);
    CHECK(Apart(Axis(pose::ApplyRotationOnAxes(belowLeft, rise, true), {1, 0, 0}), Axis(pose::ApplyRotationOnAxes(belowRight, rise, true), {1, 0, 0})) <
          1.01 * Apart(Axis(belowLeft, {1, 0, 0}), Axis(belowRight, {1, 0, 0})));
    // A view a twentieth of a degree either side of straight up: its angles
    // flip yaw by 180, and the head-turned views stay a tenth of a degree apart.
    const Rot before = Twisted(50, 89.95, 0), after = Twisted(50, 90.05, 0);
    CHECK(std::fabs(std::remainder(before.yaw - after.yaw, 360.0)) > 170);
    CHECK(Apart(Axis(pose::ApplyRotation(before, down, true), {1, 0, 0}), Axis(pose::ApplyRotation(after, down, true), {1, 0, 0})) > 10);
    CHECK(Apart(Axis(pose::ApplyRotationOnAxes(before, down, true), {1, 0, 0}), Axis(pose::ApplyRotationOnAxes(after, down, true), {1, 0, 0})) < 0.15);
    // Straight up (the angles' pole, pitch 90): tipping the head down looks
    // out along the body's yaw, read off the view's right.
    const Rot tipped = pose::ApplyRotationOnAxes(Twisted(50, 90, 0), down, true);
    CHECK(Near(tipped.pitch, 80, 1e-4) && Near(std::remainder(tipped.yaw - 50, 360.0), 0, 1e-4));
    // The head's pitch moves the picture straight up the screen of a twisted
    // view: the forward turns toward the view's own up.
    const Rot swayed = Twisted(30, 85, 3);
    pose::HeadPose nod;
    nod.pitch = 5;
    const auto f0 = Axis(swayed, {1, 0, 0}), up0 = Axis(swayed, {0, 0, 1});
    const auto f1 = Axis(pose::ApplyRotationOnAxes(swayed, nod, true), {1, 0, 0});
    const double sn = std::sin(5 * 3.14159265358979323846 / 180), cs = std::cos(5 * 3.14159265358979323846 / 180);
    CHECK(Apart(f1, {f0.X * cs + up0.X * sn, f0.Y * cs + up0.Y * sn, f0.Z * cs + up0.Z * sn}) < 1e-5);
    // A view just past straight up, tipped back toward the horizon, comes
    // back over to the side it came from: 90.05 and 10 down is 80.05.
    CHECK(Near(elevation(pose::ApplyRotationOnAxes(after, down, true)), 80.05, 0.1));

    // The horizon's yaw, read off the right, is the view's yaw with no roll,
    // and holds through the twist's swing and across straight up.
    CHECK(Near(pose::HorizonYaw({-40, 123, 0}), 123, 1e-9));
    CHECK(Near(pose::HorizonYaw({89.999, -77, 0}), -77, 1e-6));
    CHECK(std::fabs(pose::HorizonYaw(left) - pose::HorizonYaw(right)) < 0.2);
    CHECK(std::fabs(std::remainder(pose::HorizonYaw(before) - pose::HorizonYaw(after), 360.0)) < 0.1);
}

// The applier on the axes (SetTurnOnAxes): with the head tipped down and
// leaning left, Far Cry 2's view swaying either side of 85 up keeps its
// drawn view and its lean steady, where on the angles both swung.
void TestApplierOnAxes() {
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    double packet[6] = {-15.0, 0.0, 0.0, 0.0, -10.0, 0.0};  // x cm, y, z, yaw, pitch, roll

    const auto swing = [&](bool onAxes, double& viewApart, double& leanApart) {
        view::PoseApplier applier(session, [&] { return nowUs; });
        applier.SetTurnOnAxes(onAxes);
        Rot drawn[2];
        Vec3 eye[2];
        for (int t = 0; t < 200; ++t) {
            nowUs += 5000;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation = Twisted(30, 85, t % 2 ? 1 : -1);
            applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, {});
            drawn[t % 2] = rotation;
            eye[t % 2] = location;
        }
        viewApart = Apart(Axis(drawn[0], {1, 0, 0}), Axis(drawn[1], {1, 0, 0}));
        leanApart = std::hypot(eye[0].x - eye[1].x, eye[0].y - eye[1].y, eye[0].z - eye[1].z);
    };
    const double cleanApart = Apart(Axis(Twisted(30, 85, -1), {1, 0, 0}), Axis(Twisted(30, 85, 1), {1, 0, 0}));
    double angles = 0, anglesLean = 0, axes = 0, axesLean = 0;
    swing(false, angles, anglesLean);
    swing(true, axes, axesLean);
    CHECK(angles > 2.5 * cleanApart && anglesLean > 3.0);
    CHECK(axes < 1.01 * cleanApart && axesLean < 0.3);
}

// A pose computed before the frame's view is known (Compute, then ApplyLast
// with the lean query on the frame's own view): with nothing in the way it is
// the last pose laid on that view as ApplyLast lays it, and a wall the frame's eye is nearer
// than Compute's stops the eye at the wall.
struct Wall {
    float at = -1;  // cm along the cast, below 0 for none
    cameraunlock::math::Vec3 start{}, direction{};
};

cameraunlock::camera::LeanObstruction WallAt(void* context, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                             float) {
    auto& wall = *static_cast<Wall*>(context);
    wall.start = start;
    wall.direction = direction;
    if (wall.at < 0) return {true, false, 0.0f};
    return {true, true, wall.at};
}

void TestApplyLastOnTheFramesView() {
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {-15.0, 0.0, 0.0, 20.0, -5.0, 0.0};  // x cm, y, z, yaw, pitch, roll
    view::PoseApplier applier(session, [&] { return nowUs; });
    Wall wall;
    const view::LeanQuery lean{&WallAt, &wall};
    Vec3 location{};
    Rot rotation{};
    for (int i = 0; i < 60; ++i) {
        nowUs += 16'667;
        Deliver(receiver, packet, tracker, nowUs);
        location = {};
        rotation = {-10, 40, 0};
        applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, lean);
    }
    const double leaned = std::hypot(location.x, location.y, location.z);
    CHECK(leaned > 10);
    // The frame's own view, moved and turned since: the same pose laid on it.
    const Vec3 at{100, -50, 20};
    const Rot frame{-12, 44, 0};
    Vec3 expectLocation = at;
    Rot expectRotation = frame;
    applier.ApplyLast(expectLocation, expectRotation);
    Vec3 got = at;
    Rot gotRotation = frame;
    applier.ApplyLast(got, gotRotation, lean);
    CHECK(Near(got.x, expectLocation.x, 1e-6) && Near(got.y, expectLocation.y, 1e-6) && Near(got.z, expectLocation.z, 1e-6));
    CHECK(Near(gotRotation.yaw, expectRotation.yaw, 1e-9) && Near(gotRotation.pitch, expectRotation.pitch, 1e-9));
    CHECK(!Near(gotRotation.yaw, frame.yaw, 1.0));
    // A wall 4 cm from this eye along the lean: cast from this eye toward the
    // lean, the eye stops 4 cm along it.
    wall.at = 4.0f;
    got = at;
    gotRotation = frame;
    applier.ApplyLast(got, gotRotation, lean);
    CHECK(Near(wall.start.x, at.x, 1e-4) && Near(wall.start.y, at.y, 1e-4) && Near(wall.start.z, at.z, 1e-4));
    const double full = std::hypot(expectLocation.x - at.x, expectLocation.y - at.y, expectLocation.z - at.z);
    const double toward[3] = {(expectLocation.x - at.x) / full, (expectLocation.y - at.y) / full, (expectLocation.z - at.z) / full};
    CHECK(Near(wall.direction.x, toward[0], 1e-4) && Near(wall.direction.y, toward[1], 1e-4) && Near(wall.direction.z, toward[2], 1e-4));
    CHECK(Near(got.x - at.x, 4.0 * toward[0], 1e-4) && Near(got.y - at.y, 4.0 * toward[1], 1e-4) && Near(got.z - at.z, 4.0 * toward[2], 1e-4));
    CHECK(Near(gotRotation.yaw, expectRotation.yaw, 1e-9));
    // The wall is not the clamp's: the next Compute with a clear path leans as far as before.
    wall.at = -1;
    nowUs += 16'667;
    Deliver(receiver, packet, tracker, nowUs);
    location = {};
    rotation = {-10, 40, 0};
    applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, lean);
    CHECK(Near(std::hypot(location.x, location.y, location.z), leaned, 1e-3));
}

// A hitch longer than a cut's gap (an alt-tab, a load) drops the walls the lean clamp met
// before it: with the path clear after it, the eye leans its whole way at once.
void TestLeanForgetsWallsAcrossAHitch() {
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {-15.0, 0.0, 0.0, 20.0, -5.0, 0.0};
    view::PoseApplier applier(session, [&] { return nowUs; });
    Wall wall;
    const view::LeanQuery lean{&WallAt, &wall};
    Vec3 location{};
    Rot rotation{};
    const auto frame = [&] {
        Deliver(receiver, packet, tracker, nowUs);
        location = {};
        rotation = {-10, 40, 0};
        applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, lean);
        return std::hypot(location.x, location.y, location.z);
    };
    double leaned = 0;
    for (int i = 0; i < 60; ++i) {
        nowUs += 16'667;
        leaned = frame();
    }
    CHECK(leaned > 10);
    wall.at = 4.0f;
    double held = leaned;
    for (int i = 0; i < 60; ++i) {
        nowUs += 16'667;
        held = frame();
    }
    CHECK(held < 5);
    wall.at = -1;
    nowUs += 1'000'000;
    CHECK(Near(frame(), leaned, 1e-3));
}

// A cutscene's camera that holds still, entered with the head turned 30 degrees:
// each frame takes the newest pose, so the view follows the head; and a tracker
// that stops sending leaves the pose for DataFreshnessMs, then the view eases
// back onto the game's camera.
void TestStillCameraFollowsHead() {
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    view::PoseApplier applier(session, [&] { return nowUs; });
    const Rot shot{-10, 40, 0};
    const auto frame = [&](double yaw, bool send) {
        nowUs += 16'667;
        const double packet[6] = {0, 0, 0, yaw, 0, 0};
        if (send) Deliver(receiver, packet, tracker, nowUs);
        Vec3 location{};
        Rot rotation = shot;
        applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, {});
        return rotation;
    };
    for (int i = 0; i < 60; ++i) frame(30, true);
    CHECK(Near(frame(30, true).yaw, 70, 1e-3));
    // The head comes back to the middle a degree a frame; the still shot turns with it every
    // frame (behind it by the session's interpolation) and settles on the middle.
    double yaw = 30, drawn = 70;
    for (int i = 0; i < 30; ++i) {
        yaw -= 1;
        const double now = frame(yaw, true).yaw;
        CHECK(now < drawn);
        drawn = now;
    }
    for (int i = 0; i < 30; ++i) frame(0, true);
    CHECK(Near(frame(0, true).yaw, 40, 0.5));
    // The head turns back out to 20, and the tracker goes quiet there: the pose is held until
    // DataFreshnessMs has passed, then eased off.
    while (yaw < 20) yaw += 1, frame(yaw, true);
    for (int i = 0; i < 20; ++i) frame(20, true);
    const int quietFrames = static_cast<int>(view::DataFreshnessMs() / 16.667);
    for (int i = 0; i < quietFrames; ++i) CHECK(Near(frame(0, false).yaw, 60, 1.0));
    double last = frame(0, false).yaw;
    bool easing = true, between = false;
    for (int i = 0; i < 60; ++i) {
        const double now = frame(0, false).yaw;
        easing = easing && now <= last + 1e-9;
        between = between || (now > 41 && now < 59);
        last = now;
    }
    CHECK(easing && between && Near(last, 40, 1e-6));
}

// The swoop: a flight ends on its two cameras, turns the short way, rises over the head on
// the way in, and only switching the view on or off flies; anything else cuts.
void TestSwoop() {
    using flight::Flight;
    using flight::Flown;
    const Flown game{{-800, 0, 1200}, {-55, 170, 0}, 40};
    const Flown eye{{0, 0, 170}, {0, -170, 0}, 60};
    const Flown start = flight::Fly(game, eye, 0), end = flight::Fly(game, eye, 1);
    CHECK(Near(start.location.x, -800) && Near(start.location.z, 1200) && Near(start.rotation.pitch, -55) && Near(start.fov, 40));
    CHECK(Near(end.location.x, 0) && Near(end.location.z, 170) && Near(end.rotation.pitch, 0) && Near(end.fov, 60));
    // 170 to -170 is 20 degrees the short way, through 180.
    const Flown half = flight::Fly(game, eye, 0.5);
    CHECK(Near(std::remainder(half.rotation.yaw, 360.0), 180) && half.fov > 40 && half.fov < 60);
    // Lifted over the head on the way in, never below the line between the ends.
    CHECK(flight::Fly(game, eye, 0.9).location.z > 170);

    Flight f;
    Flown out;
    double ms = 0;
    // Drawn from the start (a load into first person) is a cut, not a flight.
    CHECK(!f.Step(ms, Flight::View::Drawn, game, eye, out) && f.Going() == Flight::Way::None);
    // Switched off: flies out from the eye, the whole way in kFlightSeconds.
    CHECK(f.Step(ms += 16, Flight::View::SwitchedOff, game, eye, out) && f.Going() == Flight::Way::Out);
    CHECK(out.location.z < 1200 && out.location.z > 100);
    int frames = 1;
    while (f.Step(ms += 16, Flight::View::SwitchedOff, game, eye, out)) ++frames;
    CHECK(f.At() == 0.0 && f.Going() == Flight::Way::None);
    CHECK(frames * 16 >= flight::kFlightSeconds * 1000 - 32 && frames * 16 <= flight::kFlightSeconds * 1000 + 32);
    // Switched on: flies in; a long frame moves it no more than kFlightMostAFrame.
    CHECK(f.Step(ms += 2000, Flight::View::Drawn, game, eye, out) && f.Going() == Flight::Way::In);
    CHECK(Near(f.At(), flight::kFlightMostAFrame / flight::kFlightSeconds));
    CHECK(Near(f.Share(), flight::Share(f.At())) && flight::Share(0) == 0 && flight::Share(1) == 1 && Near(flight::Share(0.5), 0.5));
    // Switched off half way in: turns round from where it is.
    const double at = f.At();
    CHECK(f.Step(ms += 16, Flight::View::SwitchedOff, game, eye, out) && f.Going() == Flight::Way::Out && f.At() < at);
    while (f.Step(ms += 16, Flight::View::SwitchedOff, game, eye, out)) {
    }
    // A gate that holds the view (Held) and lets it go cuts both ways.
    CHECK(!f.Step(ms += 16, Flight::View::Held, game, eye, out));
    CHECK(!f.Step(ms += 16, Flight::View::Drawn, game, eye, out) && f.At() == 1.0);
    CHECK(!f.Step(ms += 16, Flight::View::Held, game, eye, out) && f.At() == 0.0);
    // A gate closing part of the way out cuts the flight too.
    CHECK(!f.Step(ms += 16, Flight::View::Drawn, game, eye, out));
    CHECK(f.Step(ms += 16, Flight::View::SwitchedOff, game, eye, out) && f.Going() == Flight::Way::Out);
    CHECK(!f.Step(ms += 16, Flight::View::Held, game, eye, out) && f.At() == 0.0 && f.Going() == Flight::Way::None);
}

void TestZoomReference() {
    std::printf("-- zoom reference\n");
    ::cameraunlock::camera::ZoomReference z;
    CHECK(z.Base() == 0);
    z.Add(90, 60);
    z.Add(103.5, 20);  // a sprint
    CHECK(Near(z.Base(), 90));
    z.Add(40, 30);     // a scope
    CHECK(Near(z.Base(), 90));
    z.Add(100, 400);   // the setting changed
    CHECK(Near(z.Base(), 100));
}

// An engine whose paths are any text that does not start with a digit.
const profile::PathRules<std::string> kRules{
    [](const std::string& text) {
        if (text.empty() || (text[0] >= '0' && text[0] <= '9')) throw std::invalid_argument("bad path '" + text + "'");
        return text;
    },
    [](const std::string& text) { return text; },
};

profile::Shared<std::string> Read(const std::string& text, profile::DrawsGameFov draws = profile::DrawsGameFov::No) {
    profile::Reader r(text, "t");
    profile::Shared<std::string> p;
    profile::ReadShared(r, "test", kRules, p, draws);
    r.Finish();
    return p;
}

// The same from a file profile::Find read, named by its path.
profile::Shared<std::string> ParseFile(const std::string& text, const std::string& source) {
    profile::Reader r(text, source);
    profile::Shared<std::string> p;
    profile::ReadShared(r, "test", kRules, p);
    r.Finish();
    return p;
}

profile::BasicGlass<std::string> GlassOf(const std::string& vr) {
    profile::Reader r("schema = 1\n[vr]\n" + vr, "t");
    profile::BasicGlass<std::string> glass;
    profile::ReadGlass(r, kRules, *r.Section("vr"), glass);
    r.Finish();
    return glass;
}

void TestGlassProfile() {
    std::printf("-- the glass of a profile's [vr]\n");
    CHECK(GlassOf("").glass.empty());
    const std::string scoped = "glass = [\"player.scoped\", \"player.aims\"]\n";
    const auto plain = GlassOf(scoped), camera = GlassOf(scoped + "glass_cross = false\nglass_least = 1.14\n");
    CHECK(plain.glass == std::vector<std::string>({"player.scoped", "player.aims"}) && plain.glassCross && plain.glassLeast == uht::vr::Zoom::kGoes);
    CHECK(!camera.glassCross && camera.glassLeast == 1.14);
    CHECK(plain.glassFrom == uht::vr::Zoom::kComes && GlassOf(scoped + "glass_from = 2\n").glassFrom == 2);
    for (const char* bad : {"glass_cross = false\n", "glass_least = 1.14\n", "glass_from = 2\n", "glass = [\"player.a\"]\nglass_from = 1.1\n", "glass = [\"player.a\"]\nglass_from = 11\n", "glass = 3\n", "glass = [\"player.a\"]\nglass_least = 1.16\n", "glass = [\"player.a\"]\nglass_least = 1.0\n"})
        CHECK(Throws([&] { GlassOf(bad); }));
}

void TestSharedProfile() {
    std::printf("-- shared profile sections\n");
    const auto p = Read(R"(schema = 1
[game]
name = "Game"
exe = "game.exe"
also_exe = ["game_gog.exe"]
engine = "test"
[[gate]]
kind = "while_true"
path = "player.dead"
reason = "dead"
[[gate]]
kind = "while_above"
path = "player.count"
value = 1
unless = ["player.coop"]
[zoom]
enabled = false
base = "player.fov"
[position]
basis = "view"
[[follow]]
component = "player.torch"
[ads]
aiming = "weapon.zoomed"
)");
    CHECK(p.name == "Game" && p.exes == std::vector<std::string>({"game.exe", "game_gog.exe"}));
    CHECK(p.gates.size() == 2 && p.gates[0].reason == "dead" && p.gates[1].value == 1 && p.gates[1].unless.size() == 1);
    CHECK(!p.zoom.enabled && p.zoom.base == "player.fov" && !p.position.horizon);
    CHECK(p.follows.size() == 1 && !p.lightMultiplier);
    CHECK(p.ads && p.ads->aiming.size() == 1);
    const GameDefaults d = profile::Defaults(p);
    CHECK(!d.lightMultiplier && d.toggleKey.empty());
    CHECK(d.aimModeKey.empty());
    CHECK(profile::Defaults(Read("schema = 1\n[hotkeys]\naim_mode = \"Insert, Shift+Alt+U\"\n")).aimModeKey ==
          "Insert, Shift+Alt+U");

    const auto none = Read("schema = 1\n");
    CHECK(none.gates.empty() && none.zoom.enabled && none.position.horizon && none.follows.empty() && !none.ads);

    // Every misspelling, wrong type or foreign engine throws at load.
    CHECK(Throws([] { Read("schema = 2\n"); }));
    CHECK(Throws([] { Read("schema = 1\nmystery = 1\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[zoom]\nenabld = false\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[zoom]\nenabled = \"no\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nengine = \"unreal\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"9x\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"sometimes\"\npath = \"x\"\n"); }));
    // A key the gate's kind does not read is refused, not loaded and ignored.
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"player.dead\"\nvalue = 3\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"player.dead\"\nforbid = [\"Menu\"]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_above\"\npath = \"player.count\"\nvalue = 1\nmax_cm = 50\n"); }));
    CHECK(!Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_above\"\npath = \"player.count\"\nvalue = 1\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[follow]]\ncomponent = \"t\"\nmultiplier = 6\n"); }));
    CHECK(Throws([] {
        Read("schema = 1\n[[follow]]\ncomponent = \"t\"\nmultiplier = 1\n[[follow]]\ncomponent = \"u\"\nmultiplier = 1.5\n");
    }));
    CHECK(Read("schema = 1\n[[follow]]\ncomponent = \"t\"\nmultiplier = 1\n").lightMultiplier == 1.0);
    // The aim mode is the player's: a profile that names one is refused.
    CHECK(Throws([] { Read("schema = 1\n[ads]\naiming = \"a\"\nmode = \"stock_sights\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[follow]]\nmultiplier = 2\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[ads]\nmode = \"lean_out\"\n"); }));
    CHECK(!none.worldSpaceYaw);
    CHECK(Read("schema = 1\n[view]\nyaw_mode = \"camera\"\n").worldSpaceYaw == false);
    CHECK(Read("schema = 1\n[view]\nyaw_mode = \"world\"\n").worldSpaceYaw == true);
    CHECK(Throws([] { Read("schema = 1\n[view]\nyaw_mode = \"car\"\n"); }));
    // A section an engine reads for itself is unknown until it does.
    CHECK(Throws([] { Read("schema = 1\n[collision]\nenabled = false\n"); }));
    // [absent] ads: what the game lacks that would put sights up; one answer with [ads].
    const auto noSights = Read("schema = 1\n[absent]\nads = \"a car has no sights\"\n");
    CHECK(noSights.adsAbsent == "a car has no sights" && !noSights.ads);
    CHECK(profile::AdsOff(noSights, "otherwise") == "a car has no sights");
    CHECK(profile::AdsOff(Read("schema = 1\n"), "otherwise") == "otherwise");
    CHECK(Throws([] { Read("schema = 1\n[absent]\nads = \" \"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[ads]\naiming = \"a\"\n[absent]\nads = \"no gun\"\n"); }));
    // The other [absent] keys are an engine's own.
    CHECK(Throws([] { Read("schema = 1\n[absent]\ncrosshair = \"none\"\n"); }));
    // [view] keep_game_fov: why the game keeps its own FOV, read where the engine draws
    // GameFov and refused where it never does.
    const auto kept = Read("schema = 1\n[view]\nkeep_game_fov = \"shot by shot\"\n", profile::DrawsGameFov::Yes);
    CHECK(kept.keepGameFov == "shot by shot");
    CHECK(Read("schema = 1\n", profile::DrawsGameFov::Yes).keepGameFov.empty());
    CHECK(Throws([] { Read("schema = 1\n[view]\nkeep_game_fov = \"shot by shot\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[view]\nkeep_game_fov = \" \"\n", profile::DrawsGameFov::Yes); }));
    CHECK(Throws([] { Read("schema = 1\n[view]\nkeep_game_fov = true\n", profile::DrawsGameFov::Yes); }));
}

// Chinese, Russian, Japanese, Korean, Thai and Turkish, which no one ANSI code page but UTF-8 spells.
constexpr const wchar_t* kMixedScripts = L"\u6E38\u620F \u0438\u0433\u0440\u0430 \u30B2\u30FC\u30E0 \uAC8C\uC784 \u0E40\u0E01\u0E21 \u0131\u011F\u0130";

// Named for the process, and emptied first: Windows hands out process ids again,
// and a run that finds an earlier run's files (its twin.toml) reads two profiles
// for one game.
const std::filesystem::path& Scratch() {
    static const std::filesystem::path dir = [] {
        const auto d = std::filesystem::temp_directory_path() / (L"uht_common_tests_" + std::to_wstring(GetCurrentProcessId()) + L" " + kMixedScripts);
        std::filesystem::remove_all(d);
        std::filesystem::create_directory(d);
        return d;
    }();
    return dir;
}

std::wstring ScratchDir() { return Scratch().wstring(); }

void WriteFile(const std::wstring& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

std::string ReadText(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// A world query that fails, as a backend's does before its first cast has answered, is logged
// once, and so is its coming back; frames that keep failing or keep working log nothing more.
cameraunlock::camera::LeanObstruction Unqueried(void*, const cameraunlock::math::Vec3&, const cameraunlock::math::Vec3&, float) {
    return {false, false, 0.0f};
}

void TestLeanQueryFailureAndRecoveryAreLogged() {
    const std::wstring logFile = ScratchDir() + L"\\lean-query.log";
    cameraunlock::logging::Open(logFile);
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {-15.0, 0.0, 0.0, 20.0, -5.0, 0.0};
    view::PoseApplier applier(session, [&] { return nowUs; });
    Wall wall;
    const view::LeanQuery failing{&Unqueried, nullptr};
    const view::LeanQuery working{&WallAt, &wall};
    const auto frames = [&](const view::LeanQuery& lean, int count) {
        for (int i = 0; i < count; ++i) {
            nowUs += 16'667;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation{-10, 40, 0};
            applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, lean);
        }
    };
    frames(failing, 3);
    frames(working, 3);
    frames(failing, 1);
    frames(working, 1);
    cameraunlock::logging::Close();
    const std::string log = ReadText(logFile);
    const auto count = [&log](const std::string& line) {
        int n = 0;
        for (std::size_t at = log.find(line); at != std::string::npos; at = log.find(line, at + 1)) ++n;
        return n;
    };
    CHECK(count("lean: the world query could not run, so this lean is not kept out of walls") == 2);
    CHECK(count("lean: the world query runs again, so the lean is kept out of walls") == 2);
    CHECK(log.find("could not run") < log.find("runs again"));
}

// A lean grazing a wall can go in and out of contact every few frames. Only a change that holds for
// half a second is logged, and it counts the ones that did not; contact that keeps coming and going
// is summed up once a minute instead, or every five seconds in a dev build.
void TestLeanContactThatComesAndGoesIsLoggedOnceItHolds() {
    // With no release smoothing the eye is back out of contact five frames after the wall goes.
    const bool collision = view::CollisionEnabled();
    const float release = view::CollisionReleaseSmoothing();
    view::SetCollision(true, 0.0f);
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {-15.0, 0.0, 0.0, 20.0, -5.0, 0.0};
    view::PoseApplier applier(session, [&] { return nowUs; });
    Wall wall;
    const view::LeanQuery lean{&WallAt, &wall};
    const auto frames = [&](float at, int count) {
        for (int i = 0; i < count; ++i) {
            wall.at = at;
            nowUs += 16'667;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation{-10, 40, 0};
            applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, lean);
        }
    };
    const auto count = [](const std::string& log, const std::string& line) {
        int n = 0;
        for (std::size_t at = log.find(line); at != std::string::npos; at = log.find(line, at + 1)) ++n;
        return n;
    };
    const auto logged = [&](const wchar_t* name, const std::function<void()>& run) {
        const std::wstring file = ScratchDir() + L"\\" + name;
        cameraunlock::logging::Open(file);
        run();
        cameraunlock::logging::Close();
        return ReadText(file);
    };
    const std::string flicker = logged(L"lean-flicker.log", [&] {
        frames(-1, 60);
        for (int i = 0; i < 10; ++i) frames(0.0f, 1), frames(-1, 11);
    });
    CHECK(count(flicker, "lean: something is in the way") == 0);
    CHECK(count(flicker, "lean: clear again") == 0);
    const std::string hold = logged(L"lean-hold.log", [&] {
        frames(0.0f, 40);
        frames(-1, 120);
    });
    CHECK(count(hold, "lean: something is in the way, the eye stops 0.0 of") == 1);
    CHECK(count(hold, "(it came and went 10 times before this, never for 500 ms)") == 1);
    CHECK(count(hold, "lean: clear again") == 1);
    CHECK(count(hold, "lean: clear again (") == 0);
    // A cut that wobbles between the two thresholds stays one contact.
    const std::string wobble = logged(L"lean-wobble.log", [&] {
        for (int i = 0; i < 60; ++i) frames(14.4f, 1), frames(14.6f, 1);
        frames(-1, 120);
    });
    CHECK(count(wobble, "lean: something is in the way") == 1);
    CHECK(count(wobble, "lean: clear again") == 1);
    CHECK(count(wobble, "came and went") == 0);
    // Frames the walls were not checked on do not count towards the half second.
    const std::string gap = logged(L"lean-gap.log", [&] {
        frames(0.0f, 10);
        nowUs += 1'000'000;
        frames(0.0f, 1);
    });
    CHECK(count(gap, "lean: something is in the way") == 0);
    const std::string resumed = logged(L"lean-resumed.log", [&] {
        frames(0.0f, 30);
        frames(-1, 120);
    });
    CHECK(count(resumed, "lean: something is in the way") == 1);
    const std::string endless = logged(L"lean-endless.log", [&] {
        for (int i = 0; i < 320; ++i) frames(0.0f, 1), frames(-1, 11);
    });
    CHECK(count(endless, "lean: something is in the way") == 0);
    CHECK(count(endless, "lean: the eye went in and out of contact ") == (kDevBuild ? 12 : 1));
    CHECK(count(endless, kDevBuild ? " times in 5 s, never for 500 ms" : " times in 60 s, never for 500 ms") == (kDevBuild ? 12 : 1));
    view::SetCollision(collision, release);
}

// A release build logs the settled pose at most once a minute, however often the head settles. A dev
// build logs it each time, for a script to read: the 20 holds here and the last one.
void TestHowOftenTheSettledPoseIsLogged() {
    const std::wstring logFile = ScratchDir() + L"\\pose-gap.log";
    cameraunlock::logging::Open(logFile);
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    view::PoseApplier applier(session, [&] { return nowUs; });
    const auto hold = [&](double yaw, int count) {
        for (int i = 0; i < count; ++i) {
            // A jump that is repeated bit for bit is taken for a tracker that has lost the head.
            const double packet[6] = {0.0, 0.0, 0.0, yaw + 0.01 * (i % 2), 0.0, 0.0};
            nowUs += 16'667;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation{0, 0, 0};
            applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, {});
        }
    };
    for (int i = 0; i < 20; ++i) hold(i % 2 ? 10.0 : -10.0, 60);
    hold(25.0, 60 * 45);
    cameraunlock::logging::Close();
    const std::string log = ReadText(logFile);
    int lines = 0;
    for (std::size_t at = log.find("view: head yaw"); at != std::string::npos; at = log.find("view: head yaw", at + 1)) ++lines;
    CHECK(lines == (kDevBuild ? 21 : 2));
    CHECK(log.find("view: head yaw 25.0") != std::string::npos);
}

bool Has(const std::string& text, const char* line) { return text.find(line) != std::string::npos; }

void TestProfileByProductAndFiles() {
    std::printf("-- [game] product and files pick between profiles for one exe\n");
    const auto read = Read("schema = 1\n[game]\nexe = \"KingdomCome.exe\"\nproduct = \"KCD2\"\nfiles = [\"Data/*.pak\", \"../Engine\"]\n");
    CHECK(read.product == "KCD2" && read.files == std::vector<std::string>({"Data/*.pak", "../Engine"}));
    CHECK(Throws([] { Read("schema = 1\n[game]\nfiles = [\"Data/../x\"]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nfiles = [\"C:/x\"]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nfiles = [\"..\"]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nfiles = \"one\"\n"); }));

    const std::wstring root = ScratchDir() + L"\\by_facts";
    const std::wstring game = root + L"\\Game", bin = game + L"\\Bin", profiles = root + L"\\profiles";
    for (const std::wstring& d : {root, game, game + L"\\Engine", bin, bin + L"\\Data", profiles}) CreateDirectoryW(d.c_str(), nullptr);
    WriteFile(bin + L"\\Data\\main.pak", "x");
    WriteFile(profiles + L"\\old.toml", "schema = 1\n[game]\nname = \"old\"\nexe = \"Game.exe\"\nproduct = \"Game One\"\n");
    WriteFile(profiles + L"\\new.toml",
              "schema = 1\n[game]\nname = \"new\"\nexe = \"Game.exe\"\nproduct = \"Game Two\"\nfiles = [\"data/*.PAK\", \"../Engine\"]\n");
    int asked = 0;
    const auto find = [&](const std::string& product, const std::wstring& exeName = L"game.exe") {
        return profile::Find<profile::Shared<std::string>>(profiles, exeName, ParseFile, [&] {
            ++asked;
            return profile::ExeFacts{bin, product};
        });
    };
    CHECK(find("game one")->name == "old");
    CHECK(find("Game Two")->name == "new");
    CHECK(!find("Game Three"));
    DeleteFileW((bin + L"\\Data\\main.pak").c_str());
    CHECK(!find("Game Two"));
    asked = 0;
    CHECK(!find("Game Two", L"Other.exe") && asked == 0);
    WriteFile(profiles + L"\\twin.toml", "schema = 1\n[game]\nname = \"twin\"\nexe = \"Game.exe\"\nproduct = \"Game One\"\n");
    CHECK(Throws([&] { find("Game One"); }));
    CHECK(profile::RunningExe().directory.size() > 3);
    CHECK(profile::RunningExe().product.empty());
    CHECK(profile::detail::ModuleProductName(GetModuleHandleW(L"kernel32.dll")).find(test::UnderWine() ? "Wine" : "Windows") !=
          std::string::npos);
    CHECK(profile::detail::ExeMatches("Game-Win?4-*.exe", L"game-WIN64-shipping.exe"));
    CHECK(!profile::detail::ExeMatches("Game.exe", L"Game2.exe"));
    CHECK(profile::EngineDefaultsSource(L"C:\\g\\profiles", L"Game.Win64.exe") ==
          "engine defaults (no C:\\g\\profiles\\Game.Win64.toml, and no profile names Game.Win64.exe)");
    CHECK(profile::EngineDefaultsSource(L"p", L"game") == "engine defaults (no p\\game.toml, and no profile names game)");
}

using cameraunlock::ads::AimMode;
namespace cfg = cameraunlock::config;

void TestConfigLayers() {
    std::printf("-- config: Defaults.ini, the profile's default and the game's file\n");
    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.game.ini";
    WriteFile(defaults,
              "[Position]\r\nTrueFreeLook=true\r\nFreeLookMarker=false\r\nStockSights=false\r\nPositionLimitX=0.25\r\n"
              "[Light]\r\nLightMultiplier=2.0\r\n[Hotkeys]\r\nToggleKey=F9\r\n");

    // A new file follows Defaults.ini on every row.
    DeleteFileW(game.c_str());
    Config c = config::LoadAt(game, {}, cfg::DefaultsFile::At(defaults));
    CHECK(c.AimMode() == AimMode::TrueFreeLook && Near(c.light.multiplier, 2.0) && Near(c.position.limit_x, 0.25));
    CHECK(c.toggle_key_name == "F9" && c.data_freshness_ms == 500 && c.collision_enabled);

    // The profile's default beats Defaults.ini on a row left at default. The aim mode is
    // never one of them, so it stays Defaults.ini's.
    GameDefaults profile;
    profile.lightMultiplier = 1.0;
    profile.toggleKey = "F10";
    profile.aimModeKey = "Insert, Shift+Alt+U";
    profile.limitZ = 0.2;
    c = config::LoadAt(game, profile, cfg::DefaultsFile::At(defaults));
    CHECK(c.AimMode() == AimMode::TrueFreeLook && Near(c.light.multiplier, 1.0) && c.toggle_key_name == "F10");
    CHECK(c.true_free_look_key_name == "Insert, Shift+Alt+U");
    CHECK(Near(c.position.limit_x, 0.25) && Near(c.position.limit_z, 0.2));

    // A value in the game's file beats both.
    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Position]\r\nTrueFreeLook=true\r\nFreeLookMarker=true\r\n"
                    "StockSights=false\r\n[Light]\r\nLightMultiplier=0.5\r\n[Hotkeys]\r\nToggleKey=F11\r\n");
    c = config::LoadAt(game, profile, cfg::DefaultsFile::At(defaults));
    CHECK(c.AimMode() == AimMode::FreeLookMarker && Near(c.light.multiplier, 0.5) && c.toggle_key_name == "F11");

    // The aim key's save writes the three rows into the game's file.
    config::SaveAimMode(AimMode::SightsLocked);
    c = config::LoadAt(game, profile, cfg::DefaultsFile::At(defaults));
    CHECK(c.AimMode() == AimMode::SightsLocked);
}

// FirstPersonKey is Defaults.ini's in a game with first person, unless the
// profile gives the game its own, and is not in the file of a game without.
void TestFirstPersonKey() {
    std::printf("-- config: FirstPersonKey, global and only where the game has first person\n");
    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.fp.ini";
    const auto text = [&game] { return ReadText(game); };
    WriteFile(defaults, "");
    DeleteFileW(game.c_str());
    GameDefaults none;
    Config c = config::LoadAt(game, none, cfg::DefaultsFile::At(defaults));
    CHECK(c.first_person_key_name == "ScrollLock, Ctrl+Shift+B");
    CHECK(text().find("FirstPersonKey") == std::string::npos);

    GameDefaults fp;
    fp.firstPerson = true;
    DeleteFileW(game.c_str());
    c = config::LoadAt(game, fp, cfg::DefaultsFile::At(defaults));
    CHECK(c.first_person_key_name == "ScrollLock, Ctrl+Shift+B");
    CHECK(text().find("FirstPersonKey=default") != std::string::npos);

    WriteFile(defaults, "[Hotkeys]\r\nFirstPersonKey=F7\r\n");
    c = config::LoadAt(game, fp, cfg::DefaultsFile::At(defaults));
    CHECK(c.first_person_key_name == "F7");

    fp.firstPersonKey = "ScrollLock, Shift+Alt+B";
    c = config::LoadAt(game, fp, cfg::DefaultsFile::At(defaults));
    CHECK(c.first_person_key_name == "ScrollLock, Shift+Alt+B");

    GameDefaults wrong;
    wrong.firstPersonKey = "V";
    CHECK(Throws([&] { config::LoadAt(game, wrong, cfg::DefaultsFile::At(defaults)); }));
}

// FrameRateUnlock is on unless Defaults.ini or the game's file turns it off,
// and is in the file only of a game whose backend can unlock its frame rate.
void TestFrameRateUnlock() {
    std::printf("-- config: FrameRateUnlock, on by default and only where the game can be unlocked\n");
    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.fps.ini";
    const auto text = [&game] { return ReadText(game); };
    WriteFile(defaults, "[View]\r\nFrameRateUnlock=false\r\n");
    DeleteFileW(game.c_str());
    GameDefaults none;
    CHECK(config::LoadAt(game, none, cfg::DefaultsFile::At(defaults)).frame_rate_unlock);
    CHECK(text().find("FrameRateUnlock") == std::string::npos);

    GameDefaults unlockable;
    unlockable.frameRateUnlock = true;
    WriteFile(defaults, "");
    DeleteFileW(game.c_str());
    Config c = config::LoadAt(game, unlockable, cfg::DefaultsFile::At(defaults));
    CHECK(c.frame_rate_unlock);
    CHECK(text().find("FrameRateUnlock=default") != std::string::npos);

    WriteFile(defaults, "[View]\r\nFrameRateUnlock=false\r\n");
    c = config::LoadAt(game, unlockable, cfg::DefaultsFile::At(defaults));
    CHECK(!c.frame_rate_unlock);

    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nFrameRateUnlock=true\r\n");
    c = config::LoadAt(game, unlockable, cfg::DefaultsFile::At(defaults));
    CHECK(c.frame_rate_unlock);

    WriteFile(defaults, "");
    const std::wstring logFile = dir + L"\\fps.log";
    cameraunlock::logging::Open(logFile);
    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nFrameRateUnlock=default\r\n");
    c = config::LoadAt(game, unlockable, cfg::DefaultsFile::At(defaults));
    CHECK(c.frame_rate_unlock);

    // The unlock is put on once, at injection: an edit while the game runs says it waits for the next start, once.
    int edits = 0;
    const auto edit = [&](const std::string& rows) {
        WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n" + rows);
        std::filesystem::last_write_time(game, std::filesystem::file_time_type::clock::now() + std::chrono::minutes(++edits));
    };
    edit("[View]\r\nFrameRateUnlock=false\r\n");
    CHECK(config::ReadAgain([](const Config& read) { CHECK(!read.frame_rate_unlock); }));
    edit("[View]\r\nFrameRateUnlock=false\r\n[Light]\r\nLightMultiplier=2\r\n");
    CHECK(config::ReadAgain([](const Config&) {}));
    cameraunlock::logging::Close();
    const std::string log = ReadText(logFile);
    const char* said = "config: FrameRateUnlock is now off, and the frame rate stays unlocked until the game next starts";
    CHECK(Has(log, said) && log.find(said) == log.rfind(said));
}

// Fxaa is on unless Defaults.ini or the game's file turns it off, is in the file only of a
// game whose backend can draw the pass, and an edit while the game runs reaches the backend.
void TestFxaa() {
    std::printf("-- config: Fxaa, on by default and only where the backend can draw it\n");
    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.fxaa.ini";
    const auto text = [&game] { return ReadText(game); };
    WriteFile(defaults, "[View]\r\nFxaa=false\r\n");
    DeleteFileW(game.c_str());
    GameDefaults none;
    Config c = config::LoadAt(game, none, cfg::DefaultsFile::At(defaults));
    CHECK(c.fxaa);
    CHECK(text().find("Fxaa") == std::string::npos);

    GameDefaults drawable;
    drawable.fxaa = true;
    WriteFile(defaults, "");
    DeleteFileW(game.c_str());
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(c.fxaa);
    CHECK(text().find("Fxaa=default") != std::string::npos);

    WriteFile(defaults, "[View]\r\nFxaa=false\r\n");
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(!c.fxaa);

    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nFxaa=true\r\n");
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(c.fxaa);

    WriteFile(defaults, "");
    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nFxaa=true\r\n");
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(c.fxaa);
    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nFxaa=false\r\n");
    std::filesystem::last_write_time(game, std::filesystem::file_time_type::clock::now() + std::chrono::minutes(1));
    bool heard = true;
    CHECK(config::ReadAgain([&heard](const Config& read) { heard = read.fxaa; }));
    CHECK(!heard);
}

// MirrorsEnabled is on unless Defaults.ini or the game's file turns it off, and is in the file
// only of a game whose backend can draw the mirrors.
void TestMirrorsEnabled() {
    std::printf("-- config: MirrorsEnabled, on by default and only where the backend can draw the mirrors\n");
    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.mirrors.ini";
    const auto text = [&game] { return ReadText(game); };
    WriteFile(defaults, "[View]\r\nMirrorsEnabled=false\r\n");
    DeleteFileW(game.c_str());
    GameDefaults none;
    Config c = config::LoadAt(game, none, cfg::DefaultsFile::At(defaults));
    CHECK(c.mirrors_enabled);
    CHECK(text().find("MirrorsEnabled") == std::string::npos);

    GameDefaults drawable;
    drawable.mirrors = true;
    WriteFile(defaults, "");
    DeleteFileW(game.c_str());
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(c.mirrors_enabled);
    CHECK(text().find("MirrorsEnabled=default") != std::string::npos);

    WriteFile(defaults, "[View]\r\nMirrorsEnabled=false\r\n");
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(!c.mirrors_enabled);

    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nMirrorsEnabled=true\r\n");
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(c.mirrors_enabled);

    WriteFile(defaults, "");
    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nMirrorsEnabled=false\r\n");
    c = config::LoadAt(game, drawable, cfg::DefaultsFile::At(defaults));
    CHECK(!c.mirrors_enabled);
}

// Widescreen is on unless Defaults.ini or the game's file turns it off, is in the file only of
// a game whose backend can turn the game's bars off, and an edit to it is read again.
void TestWidescreen() {
    std::printf("-- config: Widescreen, on by default and only where the backend can turn the bars off\n");
    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.widescreen.ini";
    const auto text = [&game] { return ReadText(game); };
    WriteFile(defaults, "[View]\r\nWidescreen=false\r\n");
    DeleteFileW(game.c_str());
    GameDefaults none;
    Config c = config::LoadAt(game, none, cfg::DefaultsFile::At(defaults));
    CHECK(c.widescreen);
    CHECK(text().find("Widescreen") == std::string::npos);

    GameDefaults bars;
    bars.widescreen = true;
    WriteFile(defaults, "");
    DeleteFileW(game.c_str());
    c = config::LoadAt(game, bars, cfg::DefaultsFile::At(defaults));
    CHECK(c.widescreen);
    CHECK(text().find("Widescreen=default") != std::string::npos);

    WriteFile(defaults, "[View]\r\nWidescreen=false\r\n");
    c = config::LoadAt(game, bars, cfg::DefaultsFile::At(defaults));
    CHECK(!c.widescreen);

    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nWidescreen=true\r\n");
    c = config::LoadAt(game, bars, cfg::DefaultsFile::At(defaults));
    CHECK(c.widescreen);

    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nWidescreen=false\r\n");
    std::filesystem::last_write_time(game, std::filesystem::file_time_type::clock::now() + std::chrono::minutes(1));
    bool read = true;
    CHECK(config::ReadAgain([&read](const Config& again) { read = again.widescreen; }));
    CHECK(!read);
}

// A [[gate]] marked cutscene: the game's file carries CutsceneTracking, off by default, and
// while it is on the marked gate's hold is lifted and no other gate's is.
void TestCutsceneTracking() {
    std::printf("-- config: CutsceneTracking, off by default and only where a gate is marked cutscene\n");
    const std::string gates =
        "[[gate]]\nkind = \"while_true\"\npath = \"cutscene\"\nreason = \"a cutscene\"\ncutscene = true\n"
        "[[gate]]\nkind = \"while_true\"\npath = \"menu\"\nreason = \"a menu\"\n"
        "[[gate]]\nkind = \"while_true\"\npath = \"talk\"\nreason = \"a conversation\"\ncutscene = true\nconversation = true\n";
    const auto marked = Read("schema = 1\n" + gates);
    CHECK(marked.gates.size() == 3 && marked.gates[0].cutscene && !marked.gates[1].cutscene);
    CHECK(marked.gates[2].cutscene && marked.gates[2].conversation && !marked.gates[0].conversation);
    // Every gate's value holds; what is asked is which holds are passed over.
    const auto heldBy = [&marked](std::size_t gate) {
        return [&marked, gate] {
            return profile::CutsceneLifted(marked.gates[gate]) ? std::string{} : marked.gates[gate].reason;
        };
    };
    const GameDefaults markedDefaults = profile::Defaults(marked);
    CHECK(markedDefaults.cutscenes);
    const GameDefaults unmarked = profile::Defaults(Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"menu\"\n"));
    CHECK(!unmarked.cutscenes && unmarked.cutscenesOff.find("none of the profile's [[gate]]s is marked cutscene") == 0);
    const GameDefaults gateless = profile::Defaults(Read("schema = 1\n"));
    CHECK(!gateless.cutscenes && gateless.cutscenesOff.find("the profile names no [[gate]]") == 0);
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"x\"\ncutscene = \"yes\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"x\"\npvp = true\ncutscene = true\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"x\"\nconversation = true\n"); }));

    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.cutscenes.ini";
    const auto text = [&game] { return ReadText(game); };
    const std::wstring logFile = dir + L"\\cutscenes.log";
    cameraunlock::logging::Open(logFile);
    WriteFile(defaults, "[View]\r\nCutsceneTracking=true\r\n");
    DeleteFileW(game.c_str());
    Config c = config::LoadAt(game, unmarked, cfg::DefaultsFile::At(defaults));
    CHECK(!c.cutscene_tracking && !config::CutscenesTracked());
    CHECK(text().find("CutsceneTracking") == std::string::npos);

    WriteFile(defaults, "");
    DeleteFileW(game.c_str());
    c = config::LoadAt(game, markedDefaults, cfg::DefaultsFile::At(defaults));
    CHECK(!c.cutscene_tracking && !config::CutscenesTracked());
    CHECK(text().find("CutsceneTracking=default") != std::string::npos);
    CHECK(!profile::CutsceneLifted(marked.gates[0]) && !profile::CutsceneLifted(marked.gates[1]));

    WriteFile(defaults, "[View]\r\nCutsceneTracking=true\r\n");
    c = config::LoadAt(game, markedDefaults, cfg::DefaultsFile::At(defaults));
    CHECK(c.cutscene_tracking && config::CutscenesTracked());
    CHECK(profile::CutsceneLifted(marked.gates[0]) && !profile::CutsceneLifted(marked.gates[1]));
    CHECK(heldBy(0)().empty() && heldBy(1)() == "a menu" && heldBy(2)().empty());
    // In a VR headset a cutscene holds with the setting on too, or the player goes with its camera. A
    // conversation does not.
    vr::gHeadsetUp = true;
    CHECK(!profile::CutsceneLifted(marked.gates[0]) && profile::CutsceneLifted(marked.gates[2]));
    CHECK(profile::AskForFirstPerson(heldBy(0)).held == "a cutscene" && profile::AskForFirstPerson(heldBy(2)).held.empty());
    vr::gHeadsetUp = false;
    CHECK(profile::CutsceneLifted(marked.gates[0]) && profile::CutsceneLifted(marked.gates[2]));

    // First person keeps a cutscene's hold and passes a conversation's over, and its answer
    // stands for the pose's only where no marked gate was reached.
    profile::FirstPersonAnswer fp = profile::AskForFirstPerson(heldBy(0));
    CHECK(fp.held == "a cutscene" && !fp.standsForPose);
    fp = profile::AskForFirstPerson(heldBy(1));
    CHECK(fp.held == "a menu" && fp.standsForPose);
    fp = profile::AskForFirstPerson(heldBy(2));
    CHECK(fp.held.empty() && !fp.standsForPose);
    // A marked gate whose value does not hold is never asked about, so the answer stands.
    fp = profile::AskForFirstPerson([] { return std::string{}; });
    CHECK(fp.held.empty() && fp.standsForPose);
    // Through std::function, so the compiler does not see an ask that never returns.
    const std::function<std::string()> throwing = []() -> std::string { throw std::runtime_error("x"); };
    CHECK(Throws([&throwing] { profile::AskForFirstPerson(throwing); }));
    CHECK(profile::CutsceneLifted(marked.gates[0]));

    // An edit while the game runs reaches the gates at once.
    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[View]\r\nCutsceneTracking=false\r\n");
    std::filesystem::last_write_time(game, std::filesystem::file_time_type::clock::now() + std::chrono::minutes(1));
    CHECK(config::ReadAgain([](const Config& read) { CHECK(!read.cutscene_tracking && !config::CutscenesTracked()); }));
    CHECK(!profile::CutsceneLifted(marked.gates[0]));
    // With the setting off a conversation holds the pose and still not first person.
    CHECK(heldBy(2)() == "a conversation");
    fp = profile::AskForFirstPerson(heldBy(2));
    CHECK(fp.held.empty() && !fp.standsForPose);
    cameraunlock::logging::Close();
    const std::string log = ReadText(logFile);
    CHECK(Has(log, "feature: cutscenes off: none of the profile's [[gate]]s is marked cutscene"));
    CHECK(Has(log, "feature: cutscenes on"));
    CHECK(Has(log, "config: CutsceneTracking on, so the gates marked cutscene let the pose through"));
    CHECK(Has(log, "config: CutsceneTracking off, so cutscenes hold the pose with the other gates"));
}

constexpr const char* kNotApplied =
    "smoothing: LocalSmoothing and RemoteSmoothing are not applied, from Defaults.ini or this game's file; smoothing is "
    "set in HeadStart, on its Tracker page";

// Headstart writes Accela and AccelaPlayers into the game's file; each tracker's session runs at
// smoothing 0 whatever LocalSmoothing and RemoteSmoothing say, with the Accela stage on the
// players listed, through SessionTuningFor, Trackers::Open and Trackers::Apply.
void TestSmoothingRows() {
    std::printf("-- smoothing: Accela on the players HeadStart lists, LocalSmoothing and RemoteSmoothing not applied\n");
    // Trackers::Apply sets these process-wide; later groups get them back as they were.
    const AimMode aimMode = view::AimMode();
    const bool worldSpaceYaw = view::WorldSpaceYaw();
    const bool enabled = view::TrackingEnabled();
    const bool collision = view::CollisionEnabled();
    const float release = view::CollisionReleaseSmoothing();
    const int freshness = view::DataFreshnessMs();
    view::SetTrackingEnabled(true);

    const std::wstring dir = ScratchDir() + L"\\smoothing";
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring defaults = dir + L"\\Defaults.ini";
    const std::wstring game = dir + L"\\UniversalHeadTracking.game.ini";
    const std::wstring logFile = dir + L"\\smoothing.log";
    // Well clear of the 4242 a tracker on this machine sends to; the trackers take 51873 to 51876.
    const std::string head = "[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=51873\r\n[Smoothing]\r\n";
    int edits = 0;
    const auto edit = [&](const std::string& smoothing) {
        WriteFile(game, head + smoothing);
        std::filesystem::last_write_time(game, std::filesystem::file_time_type::clock::now() + std::chrono::minutes(++edits));
    };
    cameraunlock::logging::Open(logFile);
    CHECK(cameraunlock::logging::IsOpen());
    WriteFile(defaults, "[Smoothing]\r\nLocalSmoothing=0.6\r\nRemoteSmoothing=0.7\r\n");
    WriteFile(game, head + "Accela=0.5\r\nAccelaPlayers=2,5\r\n");
    const Config c = config::LoadAt(game, {}, cfg::DefaultsFile::At(defaults));
    CHECK(Near(c.local_smoothing, 0.6) && Near(c.remote_smoothing, 0.7));
    CHECK(Near(c.accela, 0.5) && c.accela_players == "2, 5");
    CHECK(!c.Smooths(0) && c.Smooths(1) && !c.Smooths(2) && c.Smooths(4) && !c.Smooths(7) && !c.Smooths(8));

    const view::SessionTuning one = view::SessionTuningFor(c, 0);
    const view::SessionTuning two = view::SessionTuningFor(c, 1);
    CHECK(!one.accela && Near(one.accelaAmount, 0.5));
    CHECK(two.accela && Near(two.accelaAmount, 0.5));
    CHECK(Near(two.position.limit_x, c.position.limit_x) && Near(two.position.limit_z_back, c.position.limit_z_back));
    CHECK(view::UntrackedSmoothingLine(c, 2) == "smoothing: player 5 has no tracker in this game; HeadStart's list is for every game");
    CHECK(view::UntrackedSmoothingLine(c, 1) ==
          "smoothing: players 2, 5 have no tracker in this game; HeadStart's list is for every game");
    CHECK(view::UntrackedSmoothingLine(c, 8).empty());

    {
        // A one-player game: player two is listed, and has no tracker here.
        view::Trackers solo(c);
        CHECK(Throws([&] { solo.Of(1); }));
    }
    {
        // The yaw mode the player saved is in force from the load, not from the first edit after it.
        Config local = c;
        local.world_space_yaw = false;
        view::SetWorldSpaceYaw(true);
        view::Trackers loaded(local);
        CHECK(!view::WorldSpaceYaw());
        view::SetWorldSpaceYaw(true);
    }
    {
        // The players after the first take the ports after UdpPort: only as many as the game has.
        Config top = c;
        top.udp_port = 65535;
        CHECK(!Throws([&] { view::Trackers solo(top); }));
        CHECK(Throws([&] { view::Trackers two(top, 2); }));
        top.udp_port = 65533;
        CHECK(Throws([&] { view::Trackers four(top, view::Trackers::kMaxPlayers); }));
    }
    CHECK(Throws([&] { view::Trackers five(c, view::Trackers::kMaxPlayers + 1); }));
    CHECK(Throws([&] { view::Trackers none(c, 0); }));

    {
        view::Trackers trackers(c, 2);
        view::Session& p1 = trackers.Of(0);
        view::Session& p2 = trackers.Of(1);
        CHECK(!p1.IsAccelaOn() && p2.IsAccelaOn() && Near(p2.GetAccelaAmount(), 0.5));
        CHECK(Near(p2.GetLocalSmoothing(), 0.0) && Near(p2.GetRemoteSmoothing(), 0.0));
        CHECK(Near(p2.GetPositionSettings().local_smoothing, 0.0) && Near(p2.GetPositionSettings().remote_smoothing, 0.0));
        view::PoseApplier a1(p1), a2(p2);
        const auto frame = [](view::PoseApplier& a) {
            Vec3 location{};
            Rot rotation{};
            a.Compute(1, location, rotation, 0, [] { return std::string{}; }, {}, {});
        };
        const auto watcher = [&] { return config::ReadAgain([&](const Config& read) { trackers.Apply(read); }); };
        CHECK(!watcher());

        // An edit Headstart makes: a new amount and list, read by the watcher's step and handed to
        // Apply; each session takes it at its next Compute, on the render thread.
        edit("Accela=0.25\r\nAccelaPlayers=1, 2\r\n");
        CHECK(watcher());
        CHECK(!p1.IsAccelaOn() && Near(p2.GetAccelaAmount(), 0.5));
        frame(a1);
        frame(a2);
        CHECK(p1.IsAccelaOn() && Near(p1.GetAccelaAmount(), 0.25));
        CHECK(p2.IsAccelaOn() && Near(p2.GetAccelaAmount(), 0.25));
        CHECK(Near(p1.GetLocalSmoothing(), 0.0) && Near(p1.GetRemoteSmoothing(), 0.0));

        edit("RemoteSmoothing=0.4\r\nAccela=0.25\r\nAccelaPlayers=\r\n");
        CHECK(watcher());
        frame(a1);
        frame(a2);
        CHECK(!p1.IsAccelaOn() && !p2.IsAccelaOn());
        CHECK(Near(p1.GetRemoteSmoothing(), 0.0));
    }

    {
        // Player n's tracker is whatever reaches UdpPort + n - 1, and only player n's session hears it.
        // Below 40000, where Windows gives no socket bound to port 0 a port and Headstart puts no game.
        // Each run of these tests has a pair of its own, as two can be under way at once.
        const int port = 20000 + static_cast<int>(GetCurrentProcessId() / 4 % 9500) * 2;
        Config split = c;
        split.udp_port = port;
        view::Trackers trackers(split, 2);
        view::Session& p1 = trackers.Of(0);
        view::Session& p2 = trackers.Of(1);
        WSADATA wsa;
        CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
        const SOCKET sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        CHECK(sender != INVALID_SOCKET);
        const auto send = [&](int at, double yaw) {
            const double packet[6] = {0, 0, 0, yaw, 0, 0};
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_port = htons(static_cast<u_short>(at));
            to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            CHECK(sendto(sender, reinterpret_cast<const char*>(packet), sizeof packet, 0, reinterpret_cast<const sockaddr*>(&to),
                         sizeof to) == static_cast<int>(sizeof packet));
        };
        const auto heard = [](view::Session& s) { return std::isfinite(s.MsSinceLastPacket(view::SteadyNowUs())); };
        // Sent over and over, as a tracker does: Windows can drop a datagram that arrives just as a
        // read times out.
        const auto sendUntilHeard = [&](int at, double yaw, view::Session& s) {
            for (int i = 0; i < 500 && !heard(s); ++i) {
                send(at, yaw);
                Sleep(10);
            }
            return heard(s);
        };
        CHECK(sendUntilHeard(port + 1, 20, p2));
        Sleep(100);
        CHECK(!heard(p1));
        // At a fixed time, MsSinceLastPacket changes only when the session hears another packet.
        const std::int64_t at = view::SteadyNowUs();
        const double p2Before = p2.MsSinceLastPacket(at);
        CHECK(sendUntilHeard(port, -10, p1));
        Sleep(100);
        CHECK(p2.MsSinceLastPacket(at) == p2Before);
        closesocket(sender);
        WSACleanup();
    }

    // A list edited by hand that the codec refuses is the table's to handle, at load and at a
    // reread: neither throws.
    WriteFile(game, head + "AccelaPlayers=9\r\n");
    const Config nine = config::LoadAt(game, {}, cfg::DefaultsFile::At(defaults));
    CHECK(nine.accela_players.empty() && nine.smoothed_players == 0);
    edit("AccelaPlayers=2,2\r\n");
    std::optional<Config> twice;
    CHECK(config::ReadAgain([&](const Config& read) { twice = read; }));
    CHECK(twice && twice->accela_players.empty() && twice->smoothed_players == 0);

    // The table reads AccelaPlayers with the codec, so a list it refuses here is a bug: thrown.
    Config bad;
    bad.accela_players = "2, 9";
    CHECK(Throws([&] { config::ReadSmoothedPlayers(bad); }));

    cameraunlock::logging::Close();
    const std::string log = ReadText(logFile);
    // At each of the two loads, and after the edit that changed RemoteSmoothing; not after the
    // rereads that left both as they were.
    std::size_t notApplied = 0;
    for (std::size_t at = log.find(kNotApplied); at != std::string::npos; at = log.find(kNotApplied, at + 1)) ++notApplied;
    CHECK(notApplied == 3);
    CHECK(Has(log, "smoothing: Accela 0.50 on players 2, 5, set by HeadStart"));
    CHECK(Has(log, "smoothing: Accela 0.25 on players 1, 2, set by HeadStart"));
    CHECK(Has(log, "smoothing: none of this game's trackers are smoothed"));
    CHECK(Has(log, "smoothing: player 5 has no tracker in this game; HeadStart's list is for every game"));
    CHECK(Has(log, "smoothing: players 2, 5 have no tracker in this game; HeadStart's list is for every game"));
    CHECK(Has(log, "smoothing: AccelaPlayers '2, 9' is not a player list ('9' is not a player number from 1 to 8)"));

    // Neither file sets LocalSmoothing or RemoteSmoothing away from its default: no line about them.
    const std::wstring quietLog = dir + L"\\quiet.log";
    cameraunlock::logging::Open(quietLog);
    WriteFile(defaults, "[Smoothing]\r\nLocalSmoothing=0\r\n");
    WriteFile(game, "[CameraUnlock]\r\nConfigFormat=1\r\n[Smoothing]\r\nRemoteSmoothing=0.15\r\nAccelaPlayers=1\r\n");
    const Config quiet = config::LoadAt(game, {}, cfg::DefaultsFile::At(defaults));
    CHECK(quiet.Smooths(0) && Near(quiet.accela, 0.75));
    cameraunlock::logging::Close();
    const std::string quietText = ReadText(quietLog);
    CHECK(!Has(quietText, "LocalSmoothing and RemoteSmoothing are not applied"));
    CHECK(Has(quietText, "smoothing: Accela 0.75 on players 1, set by HeadStart"));

    view::SetAimMode(aimMode);
    view::SetWorldSpaceYaw(worldSpaceYaw);
    view::SetTrackingEnabled(enabled);
    view::SetCollision(collision, release);
    view::SetDataFreshnessMs(freshness);
}

std::wstring WideUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    CHECK(n > 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string ReadBytes(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(static_cast<bool>(in));
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// A fixture table's rows: tab-separated, after the comments and the header line.
std::vector<std::vector<std::string>> Rows(const std::wstring& path) {
    std::vector<std::vector<std::string>> rows;
    std::string text = ReadBytes(path);
    bool header = true;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (header) {
            header = false;
            continue;
        }
        std::vector<std::string> cells;
        std::size_t from = 0;
        for (std::size_t tab; (tab = line.find('\t', from)) != std::string::npos; from = tab + 1) cells.push_back(line.substr(from, tab - from));
        cells.push_back(line.substr(from));
        rows.push_back(cells);
    }
    return rows;
}

// Where a game's settings and log go, by the fixture headstart-core's game_files.rs reads too.
void TestGamePaths() {
    std::printf("-- paths: the settings and log of each fixture game, central and in a data-dir folder\n");
    const std::string fixturesNarrow = UHT_APP_FIXTURES;
    const std::wstring fixtures = WideUtf8(fixturesNarrow) + L"\\game-paths";
    const paths::Known known{L"T:\\Roaming", L"T:\\Local"};
    paths::Place central;
    central.known = known;
    paths::Place dir;
    dir.dataDir = true;
    dir.folder = L"T:\\Rig";
    dir.file = L"T:\\Rig\\UniversalHeadTracking.data-dir";
    const auto rows = Rows(fixtures + L"\\paths.tsv");
    CHECK(!rows.empty());
    for (const auto& row : rows) {
        CHECK(row.size() == 5);
        const std::wstring stem = paths::StemOf(WideUtf8(row[0]));
        CHECK(central.Settings(stem) == known.roaming + L"\\" + WideUtf8(row[1]));
        CHECK(central.Log(stem, L"") == known.local + L"\\" + WideUtf8(row[2]));
        CHECK(dir.Settings(stem) == dir.folder + L"\\" + WideUtf8(row[3]));
        CHECK(dir.Log(stem, L"") == dir.folder + L"\\" + WideUtf8(row[4]));
    }
    const auto orders = Rows(fixtures + L"\\orders.tsv");
    CHECK(orders.size() >= 2);
    for (const auto& row : orders) {
        CHECK(row.size() == 3);
        const unsigned long pid = std::stoul(row[0]);
        CHECK(central.Order(pid) == known.local + L"\\" + WideUtf8(row[1]));
        CHECK(dir.Order(pid) == dir.folder + L"\\" + WideUtf8(row[2]));
    }
    CHECK(central.Log(L"Game", L".1234") == L"T:\\Local\\com.cameraunlock.desktop\\logs\\Game.1234.log");

    const auto cases = Rows(fixtures + L"\\data-dir\\cases.tsv");
    CHECK(cases.size() == 10);
    for (const auto& c : cases) {
        std::wstring folder;
        const paths::Refused why = paths::ReadDataDir(ReadBytes(fixtures + L"\\data-dir\\" + WideUtf8(c[0])), folder);
        const std::string word = c.size() > 2 ? c[2] : "";
        if (word.empty()) {
            CHECK(why == paths::Refused::kNone);
            CHECK(folder == WideUtf8(c[1]));
        } else {
            CHECK(std::string(paths::RefusedWord(why)) == word);
        }
    }

    // A data-dir file beside the backend is honoured and named; a refused one throws.
    const std::wstring scratch = ScratchDir();
    const std::wstring file = scratch + L"\\" + paths::kDataDirFile;
    {
        std::ofstream out(file, std::ios::binary);
        out << "C:\\Rigs\\ob\r\n";
    }
    const paths::Place read = paths::ForFolder(scratch, known);
    CHECK(read.dataDir && read.folder == L"C:\\Rigs\\ob" && read.file == file);
    const std::string fileText = profile::Narrow(file);
    CHECK(read.Describe() == "files: settings and log in C:\\Rigs\\ob, which " + fileText + " names");
    {
        std::ofstream out(file, std::ios::binary);
        out << "Rigs\\ob\r\n";
    }
    CHECK(Throws([&] { paths::ForFolder(scratch, known); }));
    DeleteFileW(file.c_str());
    CHECK(!paths::ForFolder(scratch, known).dataDir);

    // With no app data folder for Headstart yet, the backend makes the games and logs folders.
    const std::wstring fresh = scratch + L"\\fresh";
    paths::Place made;
    made.known = {fresh + L"\\Roaming", fresh + L"\\Local"};
    made.MakeFolders();
    CHECK(std::filesystem::is_directory(fresh + L"\\Roaming\\com.cameraunlock.desktop\\games"));
    CHECK(std::filesystem::is_directory(fresh + L"\\Local\\com.cameraunlock.desktop\\logs"));
    made.MakeFolders();
    // A file standing where a folder goes is named.
    paths::Place blocked;
    blocked.known = {fresh + L"\\Blocked", fresh + L"\\Local"};
    CHECK(CreateDirectoryW((fresh + L"\\Blocked").c_str(), nullptr));
    { std::ofstream(fresh + L"\\Blocked\\com.cameraunlock.desktop") << "x"; }
    try {
        blocked.MakeFolders();
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("Blocked\\com.cameraunlock.desktop\\games could not be made") != std::string::npos);
    }
    paths::Place leaf;
    leaf.known = {fresh + L"\\Leaf", fresh + L"\\Local"};
    CHECK(std::filesystem::create_directories(fresh + L"\\Leaf\\com.cameraunlock.desktop"));
    { std::ofstream(fresh + L"\\Leaf\\com.cameraunlock.desktop\\games") << "x"; }
    try {
        leaf.MakeFolders();
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("Leaf\\com.cameraunlock.desktop\\games could not be made") != std::string::npos);
    }
}

void TestMixedScriptFolder() {
    std::printf("-- paths: a folder no one ANSI code page spells\n");
    const std::wstring dir = ScratchDir() + L"\\mixed";
    CHECK(CreateDirectoryW(dir.c_str(), nullptr));

    cameraunlock::logging::Open(dir + L"\\Game.log");
    CHECK(cameraunlock::logging::IsOpen());
    cameraunlock::logging::Line("profile: %s", profile::Narrow(dir).c_str());
    cameraunlock::logging::Close();
    CHECK(Has(ReadText(dir + L"\\Game.log"), profile::Narrow(dir).c_str()));

    const std::wstring stem = std::wstring(kMixedScripts) + L" Game";
    WriteFile(dir + L"\\" + stem + L".toml", "schema = 1\n[game]\nname = \"mixed\"\n");
    const auto p = profile::Find<profile::Shared<std::string>>(dir, stem + L".exe", ParseFile, [] { return profile::ExeFacts{}; });
    CHECK(p && p->name == "mixed");

    paths::Place place;
    place.dataDir = true;
    place.folder = dir;
    WriteFile(dir + L"\\" + paths::kDataDirFile, profile::Narrow(dir) + "\r\n");
    CHECK(paths::ForFolder(dir, {}).folder == dir);
    const std::wstring settings = place.Settings(stem);
    WriteFile(dir + L"\\Defaults.ini", "[Light]\r\nLightMultiplier=2.5\r\n");
    const Config c = config::LoadAt(settings, {}, cameraunlock::config::DefaultsFile::At(dir + L"\\Defaults.ini"));
    CHECK(Has(ReadText(settings), "ConfigFormat="));

    // What an ANSI-only reader is given opens the same file, or the PC has no name to give it.
    const std::wstring file = dir + L"\\" + kMixedScripts + L".jar";
    WriteFile(file, "jar");
    std::string spelt;
    try {
        spelt = ansi::Path(file);
    } catch (const std::runtime_error& e) {
        std::printf("   short names are off here: %s\n", e.what());
        CHECK(!ansi::Spell(file));
        return;
    }
    const HANDLE h = CreateFileA(spelt.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
}

// The files Headstart's editor writes (crates/headstart-core/tests/options_fixtures.rs)
// read as a backend reads them.
void TestAppFixtures() {
    std::printf("-- config: the options files HeadStart writes\n");
    const std::string fixtures = UHT_APP_FIXTURES;
    const std::wstring from(fixtures.begin(), fixtures.end());
    const std::wstring dir = ScratchDir();
    const std::wstring defaults = dir + L"\\defaults-options.ini";
    const std::wstring game = dir + L"\\game-options.ini";
    CHECK(CopyFileW((from + L"/defaults-options.ini").c_str(), defaults.c_str(), FALSE));
    CHECK(CopyFileW((from + L"/game-options.ini").c_str(), game.c_str(), FALSE));

    Config c = config::LoadAt(game, {}, cfg::DefaultsFile::At(defaults));
    CHECK(c.udp_port == 50123 && c.AimMode() == AimMode::StockSights && Near(c.position.limit_x, 0.25));
    CHECK(c.toggle_key_name == "F9" && Near(c.light.multiplier, 2.0) && Near(c.remote_smoothing, 0.3));

    DeleteFileW(game.c_str());
    c = config::LoadAt(game, {}, cfg::DefaultsFile::At(defaults));
    CHECK(c.AimMode() == AimMode::FreeLookMarker && Near(c.remote_smoothing, 0.3) && c.udp_port == 4242);
}

// What each aim mode does to a held pose with the sights up, through a real
// receiver handed OpenTrack packets, on a clock the test steps itself.
void TestAimModes() {
    std::printf("-- aim modes with the sights up\n");
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    view::PoseApplier applier(session, [&] { return nowUs; });

    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {8.0, 0.0, 0.0, 20.0, 10.0, 5.0};  // x cm, y, z, yaw, pitch, roll

    bool up = false;
    std::string gate;
    const auto frame = [&] {
        Vec3 location{};
        Rot rotation{};
        applier.Compute(1, location, rotation, 0, [&] { return gate; }, {}, [&] { return up; });
    };
    // Frames 5 ms apart, each after a packet.
    const auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 5) {
            nowUs += 5000;
            Deliver(receiver, packet, tracker, nowUs);
            frame();
        }
    };
    const auto last = [&] {
        pose::HeadPose h;
        applier.Last(h);
        return h;
    };

    view::SetAimMode(AimMode::SightsLocked);
    run(1000);
    const pose::HeadPose hip = last();
    CHECK(std::fabs(hip.yaw) > 15 && std::fabs(hip.x) > 0.05f && std::fabs(hip.roll) > 3);
    CHECK(applier.SightsUp() == 0);

    const auto sightsUp = [&](AimMode mode) {
        view::SetAimMode(mode);
        up = true;
        run(400);
        return last();
    };
    const auto lower = [&] {
        up = false;
        run(400);
    };

    pose::HeadPose h = sightsUp(AimMode::SightsLocked);
    CHECK(Near(h.x, 0, 1e-3) && Near(h.yaw, hip.yaw, 0.5) && Near(h.roll, hip.roll, 0.5));
    CHECK(applier.MarkerOpacity() == 0 && Near(applier.SightsUp(), 1.0));
    lower();
    CHECK(Near(last().x, hip.x, 1e-3) && Near(applier.SightsUp(), 0));

    h = sightsUp(AimMode::TrueFreeLook);
    CHECK(Near(h.x, hip.x, 1e-3) && Near(h.yaw, hip.yaw, 0.5) && applier.MarkerOpacity() == 0);
    // The aim key mid-aim rides the lean's fade.
    view::SetAimMode(AimMode::SightsLocked);
    run(400);
    CHECK(Near(last().x, 0, 1e-3));
    lower();

    h = sightsUp(AimMode::FreeLookMarker);
    CHECK(Near(h.x, hip.x, 1e-3) && Near(applier.MarkerOpacity(), 1.0));
    lower();
    CHECK(applier.MarkerOpacity() == 0);

    // A gate closing with the sights up: the sights stay up while the pose eases off, then go.
    sightsUp(AimMode::SightsLocked);
    gate = "menu";
    run(100);
    CHECK(Near(applier.SightsUp(), 1.0) && applier.MarkerOpacity() == 0);
    run(400);
    CHECK(applier.SightsUp() == 0);
    gate.clear();
    lower();

    h = sightsUp(AimMode::StockSights);
    CHECK(Near(applier.SightsUp(), 1.0));
    CHECK(Near(h.yaw, 0, 1e-3) && Near(h.pitch, 0, 1e-3) && Near(h.x, 0, 1e-3) && Near(h.roll, hip.roll, 0.5));
    lower();
    CHECK(Near(last().yaw, hip.yaw, 0.5));

    // A scope's overlay makes the sights stock sights in any aim mode, the
    // marker included, and gives the player's mode back as it goes.
    for (const AimMode mode : {AimMode::SightsLocked, AimMode::FreeLookMarker, AimMode::TrueFreeLook}) {
        view::SetAimMode(mode);
        up = true;
        run(400);
        applier.SetStockSights("a scope's overlay is up");
        CHECK(applier.Mode() == AimMode::StockSights);
        run(400);
        h = last();
        CHECK(Near(h.yaw, 0, 1e-3) && Near(h.pitch, 0, 1e-3) && Near(h.x, 0, 1e-3) && Near(h.y, 0, 1e-3) && Near(h.z, 0, 1e-3));
        CHECK(Near(h.roll, hip.roll, 0.5) && applier.MarkerOpacity() == 0);
        applier.SetStockSights("");
        CHECK(applier.Mode() == mode);
        lower();
        CHECK(Near(last().yaw, hip.yaw, 0.5) && Near(last().x, hip.x, 1e-3));
    }
    view::SetAimMode(AimMode::SightsLocked);
    // The scope's zoom scales what is left of the turn as it eases out: at a
    // 12 degree FOV against 70 the view is never further off the clean aim
    // than the head turn's tangent scaled by tan 6 / tan 35 (about 3 degrees
    // for 20, where held as a menu it eased back from all 20), and is on it in
    // 150 ms.
    {
        const auto zoomed = [&](double fov, int ms) {
            for (int t = 0; t < ms; t += 5) {
                nowUs += 5000;
                Deliver(receiver, packet, tracker, nowUs);
                Vec3 location{};
                Rot rotation{};
                applier.Compute(1, location, rotation, fov, [&] { return gate; }, {}, [&] { return up; });
            }
        };
        zoomed(70.0, 1000);
        CHECK(Near(last().yaw, hip.yaw, 0.5));
        up = true;
        applier.SetStockSights("a scope's overlay is up");
        constexpr double kRad = 3.14159265358979 / 180.0;
        const double factor = std::tan(6.0 * kRad) / std::tan(35.0 * kRad);
        const double limit = std::atan(std::tan(std::fabs(hip.yaw) * kRad) * factor) / kRad;
        bool within = true;
        for (int t = 0; t < 150; t += 5) {
            zoomed(12.0, 5);
            within = within && std::fabs(last().yaw) <= limit + 1e-2;
        }
        CHECK(within && limit < 3.5);
        zoomed(12.0, 10);
        CHECK(Near(last().yaw, 0, 1e-3) && Near(last().pitch, 0, 1e-3));
        applier.SetStockSights("");
        up = false;
        zoomed(70.0, 400);
    }

    // A held lean keeps the turn and puts no offset on the eye, and lets go.
    view::SetAimMode(AimMode::SightsLocked);
    applier.HoldLean(true);
    run(50);
    h = last();
    CHECK(Near(h.x, 0, 1e-6) && Near(h.y, 0, 1e-6) && Near(h.z, 0, 1e-6) && Near(h.yaw, hip.yaw, 0.5));
    {
        Vec3 location{};
        Rot rotation{};
        nowUs += 5000;
        Deliver(receiver, packet, tracker, nowUs);
        applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, {}, [&] { return up; });
        CHECK(Near(location.x, 0, 1e-6) && Near(location.y, 0, 1e-6) && Near(location.z, 0, 1e-6));
    }
    applier.HoldLean(false);
    run(50);
    CHECK(Near(last().x, hip.x, 1e-3));

    // A tracker silent past DataFreshnessMs holds the pose off.
    view::SetDataFreshnessMs(100);
    nowUs += 200'000;
    frame();
    CHECK(Near(last().yaw, hip.yaw, 0.5));  // still easing out from the pose it had
    nowUs += 500'000;
    frame();
    pose::HeadPose none;
    CHECK(!applier.Last(none));
}

// A centred head is a pose laid on the view, which a backend that acts on
// every posed view (the Dunia held weapon's angle) counts on; a pose eased off
// by a gate is not.
void TestCentredHeadIsPosed() {
    std::printf("-- a centred head is posed\n");
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    view::PoseApplier applier(session, [&] { return nowUs; });
    const sockaddr_in tracker = LoopbackTracker();
    const double centred[6] = {0, 0, 0, 0, 0, 0};
    std::string gate;
    const auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 5) {
            nowUs += 5000;
            Deliver(receiver, centred, tracker, nowUs);
            Vec3 location{};
            Rot rotation{};
            applier.Compute(1, location, rotation, 0, [&] { return gate; }, {}, {});
        }
    };
    run(1000);
    pose::HeadPose h;
    CHECK(applier.Last(h));
    CHECK(Near(h.yaw, 0, 1e-6) && Near(h.pitch, 0, 1e-6) && Near(h.x, 0, 1e-6));
    gate = "menu";
    run(2000);
    CHECK(!applier.Last(h));
    gate.clear();
    run(5);
    CHECK(applier.Last(h));
}

void TestZoomScale() {
    std::printf("-- zoom scale\n");
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    view::PoseApplier applier(session, [&] { return nowUs; });
    applier.SetZoomBase(70);

    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {8.0, 0.0, 0.0, 20.0, 10.0, 5.0};

    const auto yawAt = [&](double fov) {
        for (int t = 0; t < 1000; t += 5) {
            nowUs += 5000;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation{};
            applier.Compute(1, location, rotation, fov, [] { return std::string{}; }, {}, {});
        }
        pose::HeadPose h;
        applier.Last(h);
        return h.yaw;
    };

    const float full = yawAt(70);
    CHECK(std::fabs(full) > 15);
    const float narrow = yawAt(35);
    CHECK(std::fabs(narrow) < std::fabs(full) * 0.6f);
    CHECK(Near(yawAt(100), full, 1e-3));
}

// A player who stands inside the game: the character's head goes by theirs, and the tracker's pose eases in after.
void TestStanding() {
    std::printf("-- a frame that a VR headset turns\n");
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {10.0, 5.0, 0.0, 20.0, 10.0, 0.0};
    view::PoseApplier a(session, [&] { return nowUs; });
    const auto drawn = [&] {
        nowUs += 16'000;
        Deliver(receiver, packet, tracker, nowUs);
        Vec3 location{};
        Rot rotation{};
        a.Compute(1, location, rotation, 60.0, [] { return std::string{}; }, {}, {});
        return rotation.yaw;
    };
    double full = 0;
    for (int i = 0; i < 200; ++i) full = drawn();
    CHECK(std::fabs(full) > 1);

    a.Stand({30.0f, -12.0f, 4.0f, 0, 0, 0}, "the player's head is in the game itself");
    pose::HeadPose last;
    CHECK(a.Last(last) && last.yaw == 30.0f && last.pitch == -12.0f && last.roll == 4.0f);
    CHECK(a.RigOffset().x == 0 && a.RigOffset().y == 0 && a.RigOffset().z == 0 && a.MarkerOpacity() == 0);
    // Nothing of that frame is given again for a call of the next one.
    Vec3 location{};
    Rot rotation{};
    CHECK(!a.Replay(1, true, location, rotation));

    const double first = drawn();
    CHECK(std::fabs(first) < std::fabs(full) * 0.2);
    double after = 0;
    for (int i = 0; i < 200; ++i) after = drawn();
    CHECK(Near(after, full, 1e-2));
}

// After the Unity Mono host's PoseShaperTests (managed/UniversalHeadTracking.Unity.Tests): Nippon
// Marathon's [first_person] fov is 65 over a race camera easing its own FOV, 18 to 20.5 degrees there.
void TestFirstPersonZoom() {
    std::printf("-- zoom with first person and the swoop\n");
    using view::DrawnFov;
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {10.0, 5.0, 0.0, 20.0, 10.0, 0.0};
    constexpr double kHalfDegToRad = 3.14159265358979323846 / 360.0;
    const auto scale = [&](double fov, double base) { return std::tan(fov * kHalfDegToRad) / std::tan(base * kHalfDegToRad); };

    // `seconds` of frames 0.1 s apart drawn at `fov`, and the pose the last one put on.
    const auto drawFor = [&](view::PoseApplier& a, double seconds, const DrawnFov& fov) {
        const int frames = (std::max)(1, static_cast<int>(std::lround(seconds * 10)));
        for (int i = 0; i < frames; ++i) {
            nowUs += 100'000;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation{};
            a.Compute(1, location, rotation, fov, [] { return std::string{}; }, {}, {});
        }
        pose::HeadPose h;
        CHECK(a.Last(h));
        a.NoPose();
        pose::HeadPose none;
        CHECK(!a.Last(none) && a.RigOffset().x == 0 && a.MarkerOpacity() == 0);
        return h;
    };

    {
        // A number is the game camera's FOV.
        const DrawnFov n = 40.0;
        CHECK(n.whose == DrawnFov::Whose::GameCamera && n.deg == 40.0);
        CHECK(DrawnFov::FirstPerson(65).whose == DrawnFov::Whose::FirstPerson);
        const DrawnFov f = DrawnFov::Flown(52, 0.25);
        CHECK(f.whose == DrawnFov::Whose::Flown && f.deg == 52 && f.share == 0.25);
    }

    {
        // First person at a fixed FOV keeps the full response, narrower or wider than the game camera's.
        view::PoseApplier a(session, [&] { return nowUs; });
        const pose::HeadPose full = drawFor(a, 60, 20.5);
        CHECK(Near(a.ZoomBase(), 20.5));
        for (double fov : {65.0, 20.5, 18.0, 10.0}) {
            const pose::HeadPose h = drawFor(a, 0.1, DrawnFov::FirstPerson(fov));
            CHECK(Near(h.yaw, full.yaw, 1e-4) && Near(h.pitch, full.pitch, 1e-4) && Near(h.x, full.x, 1e-6) && Near(h.y, full.y, 1e-6));
        }
    }

    {
        // A view that changed shape counts again: ten minutes at 106.3, then the half of a split
        // screen drawn at 87.2 is the reference after its first frames.
        view::PoseApplier a(session, [&] { return nowUs; });
        drawFor(a, 600, 106.3);
        a.ResetZoomReference();
        CHECK(a.ZoomBase() == 0);
        drawFor(a, 1, 87.2);
        CHECK(Near(a.ZoomBase(), 87.25));
    }

    {
        // Ten minutes in first person leave the game camera's reference where it was.
        view::PoseApplier a(session, [&] { return nowUs; });
        const pose::HeadPose full = drawFor(a, 30, 20.0);
        drawFor(a, 600, DrawnFov::FirstPerson(65));
        CHECK(Near(a.ZoomBase(), 20.0));
        pose::HeadPose h = drawFor(a, 0.1, 20.0);
        CHECK(Near(h.yaw, full.yaw, 1e-4) && Near(h.x, full.x, 1e-6));
        h = drawFor(a, 0.1, 10.0);
        CHECK(Near(h.x, full.x * scale(10, 20), 1e-5));
        // The same stint given as the game camera's would have moved it: the bug this guards.
        view::PoseApplier counted(session, [&] { return nowUs; });
        drawFor(counted, 30, 20.0);
        drawFor(counted, 600, 65.0);
        CHECK(Near(counted.ZoomBase(), 65.0));
    }

    {
        // Out of first person the game camera zooming scales the response.
        view::PoseApplier a(session, [&] { return nowUs; });
        const pose::HeadPose full = drawFor(a, 60, 20.5);
        const pose::HeadPose h = drawFor(a, 0.1, 18.0);
        CHECK(Near(h.x, full.x * scale(18, 20.5), 1e-5));
        CHECK(std::fabs(h.yaw) < std::fabs(full.yaw) && std::fabs(h.yaw) > 0);
    }

    for (const bool counts : {false, true}) {
        // Sights told by the view being narrower than the reference: left out of the reference, a
        // narrower FOV setting would be aimed for good, and never taken up.
        view::PoseApplier a(session, [&] { return nowUs; });
        a.SetZoomReferenceCountsAiming(counts);
        double fov = 65;
        const auto zoomed = [&] { return a.ZoomBase() > 0 && scale(fov, a.ZoomBase()) < 0.95; };
        const auto draw = [&](double seconds) {
            for (int i = 0; i < static_cast<int>(std::lround(seconds * 10)); ++i) {
                nowUs += 100'000;
                Deliver(receiver, packet, tracker, nowUs);
                Vec3 location{};
                Rot rotation{};
                a.Compute(1, location, rotation, fov, [] { return std::string{}; }, {}, zoomed);
            }
        };
        draw(60);
        fov = 55;
        draw(600);
        CHECK(Near(a.ZoomBase(), counts ? 55.0 : 65.0));
        CHECK(zoomed() == !counts);
    }

    {
        // Aiming soon after the start, longer than the player had been at the hip, leaves the
        // reference at the hip's FOV, so the next aim is still told.
        view::PoseApplier a(session, [&] { return nowUs; });
        a.SetZoomReferenceCountsAiming(true);
        double fov = 65;
        std::string held;
        const auto zoomed = [&] { return a.ZoomBase() > 0 && scale(fov, a.ZoomBase()) < 0.95; };
        const auto draw = [&](double seconds) {
            for (int i = 0; i < static_cast<int>(std::lround(seconds * 10)); ++i) {
                nowUs += 100'000;
                Deliver(receiver, packet, tracker, nowUs);
                Vec3 location{};
                Rot rotation{};
                a.Compute(1, location, rotation, fov, [&] { return held; }, {}, zoomed);
            }
        };
        const double most = view::PoseApplier::kAimedCountsAfterSeconds;
        draw(4);
        fov = 36;
        draw(25);
        CHECK(Near(a.ZoomBase(), 65.0));
        fov = 65;
        draw(2);
        fov = 36;
        draw(0.5);
        CHECK(zoomed());
        // Two aims, each shorter than the limit, do not add up across the time at the hip between.
        draw(most - 5);
        fov = 65;
        draw(1);
        fov = 36;
        draw(most - 5);
        CHECK(Near(a.ZoomBase(), 65.0));
        // Nor across a gate held in the middle of one.
        held = "a menu";
        draw(1);
        held.clear();
        draw(10);
        CHECK(Near(a.ZoomBase(), 65.0));
        // An aim held past the limit counts from there.
        draw(most + 60);
        CHECK(Near(a.ZoomBase(), 36.0));
    }

    {
        // The swoop eases the response with the flight and leaves the reference alone; first
        // person wider than the reference.
        view::PoseApplier a(session, [&] { return nowUs; });
        const pose::HeadPose full = drawFor(a, 60, 20.5);
        const pose::HeadPose game = drawFor(a, 0.1, 18.0);
        CHECK(game.x < full.x);
        CHECK(Near(drawFor(a, 0.1, DrawnFov::Flown(18.0, 0.0)).x, game.x, 1e-6));
        const float mid = drawFor(a, 0.1, DrawnFov::Flown(19.5, 0.5)).x;
        CHECK(mid > game.x && mid < full.x);
        CHECK(Near(drawFor(a, 0.1, DrawnFov::Flown(65.0, 1.0)).x, full.x, 1e-6));
        CHECK(Near(drawFor(a, 0.1, DrawnFov::FirstPerson(65.0)).x, full.x, 1e-6));
        drawFor(a, 600, DrawnFov::Flown(40.0, 0.5));
        CHECK(Near(a.ZoomBase(), 20.5));
        CHECK(Near(drawFor(a, 0.1, 18.0).x, game.x, 1e-6));
    }

    {
        // First person narrower than the reference: the flight still ends at full scale where first
        // person starts, and starts at the game camera's scale, both ways, with no jump between.
        view::PoseApplier a(session, [&] { return nowUs; });
        const pose::HeadPose full = drawFor(a, 60, 90.0);
        const pose::HeadPose game = drawFor(a, 0.1, 60.0);
        CHECK(Near(game.x, full.x * scale(60, 90), 1e-5));
        const flight::Flown from{{}, {}, 60.0}, to{{}, {}, 50.0};
        const auto flownAt = [&](double at) {
            return drawFor(a, 0.1, DrawnFov::Flown(flight::Fly(from, to, at).fov, flight::Share(at))).x;
        };
        float before = game.x;
        float most = 0;
        for (int i = 0; i <= 20; ++i) {
            const float x = flownAt(i / 20.0);
            most = (std::max)(most, std::fabs(x - before));
            before = x;
        }
        CHECK(Near(flownAt(0.0), game.x, 1e-6));
        CHECK(Near(flownAt(1.0), full.x, 1e-6));
        CHECK(Near(drawFor(a, 0.1, DrawnFov::FirstPerson(50.0)).x, full.x, 1e-6));
        CHECK(most < (full.x - game.x) * 0.2f);
        for (int i = 20; i >= 0; --i) flownAt(i / 20.0);
        CHECK(Near(drawFor(a, 0.1, 60.0).x, game.x, 1e-6));
        CHECK(Near(a.ZoomBase(), 90.0));
    }
}

void TestForwardStop() {
    std::printf("-- the eye relief with the sights up\n");
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    view::PoseApplier applier(session, [&] { return nowUs; });
    applier.SetForwardStop(0.15f);
    view::PoseApplier unstopped(session, [&] { return nowUs; });

    const sockaddr_in tracker = LoopbackTracker();
    double packet[6] = {8.0, 0.0, -30.0, 0.0, 0.0, 0.0};  // x cm, y, z, yaw, pitch, roll

    bool up = false;
    const auto run = [&](view::PoseApplier& a, int ms) {
        for (int t = 0; t < ms; t += 5) {
            nowUs += 5000;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation{};
            a.Compute(1, location, rotation, 0, [] { return std::string{}; }, {}, [&] { return up; });
        }
        pose::HeadPose h;
        a.Last(h);
        return h;
    };

    view::SetAimMode(AimMode::SightsLocked);
    const pose::HeadPose hip = run(applier, 1000);
    // A lean in is a negative z: 30 cm in, past the 15 cm stop.
    CHECK(Near(hip.z, -0.30, 1e-3) && std::fabs(hip.x) > 0.05f);
    up = true;
    pose::HeadPose h = run(applier, 400);
    CHECK(Near(h.z, -0.15, 1e-3) && Near(h.x, 0, 1e-3));
    view::SetAimMode(AimMode::TrueFreeLook);
    h = run(applier, 400);
    CHECK(Near(h.z, -0.15, 1e-3) && Near(h.x, hip.x, 1e-3));
    view::SetAimMode(AimMode::StockSights);
    h = run(applier, 400);
    CHECK(Near(h.z, 0, 1e-3));
    up = false;
    h = run(applier, 400);
    CHECK(Near(h.z, -0.30, 1e-3));

    // A lean back is not held.
    view::SetAimMode(AimMode::SightsLocked);
    packet[2] = 5.0;
    const pose::HeadPose back = run(applier, 1000);
    up = true;
    h = run(applier, 400);
    CHECK(back.z > 0.01f && Near(h.z, back.z, 1e-3));

    // With no stop the lean along the view eases out with the rest.
    packet[2] = -30.0;
    up = false;
    run(unstopped, 1000);
    up = true;
    h = run(unstopped, 400);
    CHECK(Near(h.z, 0, 1e-3));
    up = false;
}

void TestRigEasesWithGate() {
    std::printf("-- the rig's share eases off with a gate\n");
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    view::PoseApplier applier(session, [&] { return nowUs; });
    applier.SetAdsRig(true);

    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {8.0, 0.0, 0.0, 0.0, 0.0, 0.0};  // 8 cm across the view

    bool held = false;
    const auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 5) {
            nowUs += 5000;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            Rot rotation{};
            applier.Compute(1, location, rotation, 0, [&] { return held ? std::string("a gate") : std::string{}; }, {},
                            [] { return true; });
        }
        const Vec3 o = applier.RigOffset();
        return std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z);
    };

    view::SetAimMode(AimMode::SightsLocked);
    const double up = run(1500);
    CHECK(up > 5);
    // A gate closing mid-aim: the rig's share goes as the camera's does, not at once.
    held = true;
    const double first = run(5);
    CHECK(first > up * 0.9 && first <= up + 1e-6);
    const double mid = run(200);
    CHECK(mid > 0.01 && mid < first);
    CHECK(run(400) == 0);
}

void TestGateOpensMidEase() {
    std::printf("-- a gate that opens while the view eases off eases on from where it is\n");
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 1'000'000'000;
    view::PoseApplier applier(session, [&] { return nowUs; });
    const sockaddr_in tracker = LoopbackTracker();
    const double packet[6] = {0.0, 0.0, 0.0, 20.0, 0.0, 0.0};  // yaw 20

    bool held = false;
    const auto run = [&](int ms) {
        Rot rotation{};
        for (int t = 0; t < ms; t += 5) {
            nowUs += 5000;
            Deliver(receiver, packet, tracker, nowUs);
            Vec3 location{};
            rotation = {};
            applier.Compute(1, location, rotation, 0, [&] { return held ? std::string("a gate") : std::string{}; }, {},
                            [] { return false; });
        }
        return std::fabs(rotation.yaw);
    };
    const auto close = [&](int ms) {
        held = true;
        const double yaw = run(ms);
        held = false;
        return yaw;
    };

    const double full = run(1000);
    CHECK(full > 15);
    // Held for one frame: the next frame is where the view was, not the clean view.
    CHECK(Near(close(5), full, 0.5));
    CHECK(Near(run(5), full, 0.5));
    // Held for half the ease: on from the half that was left, and back to all of it.
    const double half = close(200);
    CHECK(half > full * 0.3 && half < full * 0.7);
    CHECK(Near(run(5), half, 1.0));
    CHECK(Near(run(400), full, 0.5));
    // Held again part of the way on: the ease off, then on, both carry on from that share.
    held = true;
    run(400);
    held = false;
    const double part = run(100);
    CHECK(part > 0.5 && part < full * 0.5);
    const double less = close(100);
    CHECK(less > 0.1 && less < part);
    const double back = run(5);
    CHECK(Near(back, less, 1.0) && back < full * 0.5);
}

void TestGateAtCutDrops() {
    std::printf("-- a gate closing on a camera cut drops the pose at once\n");
    const double packet[6] = {0.0, 0.0, 0.0, 20.0, 0.0, 0.0};  // yaw 20
    const sockaddr_in tracker = LoopbackTracker();

    struct Cut {
        double moveCm = 0, toYaw = 170, toPitch = 0, fov = 60;
        int msBeforeGate = 0;  // the cut this long before the gate closes; negative after it
        bool toggle = false;   // the toggle holds the pose, not a gate
        double fromPitch = 0;  // the view's pitch before the cut
        bool lost = false;     // the tracker stops sending, not a gate
    };
    // The view at yaw 170, then the cut and the gate. Whether the pose still
    // applies 10 ms after the later of the two.
    const auto applies = [&](const Cut& c) {
        cameraunlock::UdpReceiver receiver;
        view::Session session(receiver);
        session.SetLocalSmoothing(0.0f);
        std::int64_t nowUs = 1'000'000'000;
        view::PoseApplier applier(session, [&] { return nowUs; });
        bool held = false;
        Vec3 eye{};
        Rot aim{c.fromPitch, 170, 0};
        double fovNow = 60;
        bool sending = true;
        const auto frame = [&] {
            nowUs += 5000;
            if (sending)
                Deliver(receiver, packet, tracker, nowUs);
            Vec3 location = eye;
            Rot rotation = aim;
            applier.Compute(1, location, rotation, fovNow, [&] { return held ? std::string("a cut scene") : std::string{}; }, {},
                            [] { return false; });
        };
        const auto cut = [&] {
            eye.x += c.moveCm;
            aim = {c.toPitch, c.toYaw, 0};
            fovNow = c.fov;
        };
        const auto close = [&] {
            if (c.toggle) view::SetTrackingEnabled(false);
            else held = true;
        };
        for (int t = 0; t < 1500; t += 5) frame();
        if (c.lost) {
            // The tracker's freshness runs out, then the view eases off.
            view::SetDataFreshnessMs(100);
            sending = false;
            for (int t = 0; t < 150; t += 5) frame();
            cut();
            frame();
            if (c.msBeforeGate > 0) {
                for (int t = 0; t < c.msBeforeGate; t += 5) frame();
                held = true;
                frame();
            }
            view::SetDataFreshnessMs(500);
            pose::HeadPose last;
            return applier.Last(last);
        }
        if (c.msBeforeGate >= 0) {
            cut();
            for (int t = 0; t < c.msBeforeGate; t += 5) frame();
            close();
        } else {
            close();
            for (int t = 0; t < -c.msBeforeGate; t += 5) frame();
            cut();
        }
        frame();
        frame();
        view::SetTrackingEnabled(true);
        pose::HeadPose last;
        return applier.Last(last);
    };
    // No cut, or turns a player makes: the view eases off the pose.
    CHECK(applies({}));
    CHECK(applies({.moveCm = 30, .toYaw = 180, .fov = 58}));
    CHECK(applies({.toYaw = -170}));                // 20 degrees across the wrap at 180
    CHECK(applies({.toYaw = 100, .toPitch = 89, .fromPitch = 89}));  // yaw swinging with the view straight up
    // The eye jumping, the view turning or the FOV changing past a player's own input.
    CHECK(!applies({.moveCm = 600}));
    CHECK(applies({.moveCm = 300}));  // past the clamp's jump, short of a shot's: a car at speed
    CHECK(!applies({.toYaw = 80}));
    CHECK(!applies({.fov = 16.5}));
    // A cut up to 150 ms before the gate closes, or any while the view eases off.
    CHECK(!applies({.fov = 16.5, .msBeforeGate = 100}));
    CHECK(!applies({.fov = 16.5, .msBeforeGate = 140}));
    CHECK(applies({.fov = 16.5, .msBeforeGate = 160}));
    CHECK(applies({.fov = 16.5, .msBeforeGate = 200}));
    CHECK(!applies({.fov = 16.5, .msBeforeGate = -80}));
    // The toggle eases off whatever the camera did.
    CHECK(applies({.fov = 16.5, .toggle = true}));
    CHECK(applies({.fov = 16.5, .msBeforeGate = -80, .toggle = true}));
    // A lost tracker eases through a cut, and a gate closing well after that cut, still in the ease, eases on.
    CHECK(applies({.fov = 16.5, .lost = true}));
    CHECK(applies({.fov = 16.5, .msBeforeGate = 200, .lost = true}));
    CHECK(!applies({.fov = 16.5, .msBeforeGate = 100, .lost = true}));
}

void TestAimMarker() {
    std::printf("-- aim marker\n");
    // The head turned 30 degrees right: the aim sits left of the middle by
    // tan 30 over the half-width's tangent, and on the horizon.
    const auto right = view::marker::AimInView({0, 90, 0}, {0, 120, 0});
    CHECK(right && Near(right->x, -std::tan(30 * 3.14159265358979323846 / 180)) && Near(right->y, 0));
    const view::marker::Pixel at = view::marker::OnScreen(*right, {1.0, true}, 1600, 900);
    CHECK(Near(at.x, 800 - 0.5 * 1600 * std::tan(30 * 3.14159265358979323846 / 180) / (1600.0 / 900)) && Near(at.y, 450));
    // The same through a horizontal FOV of the same frame.
    const view::marker::Pixel across = view::marker::OnScreen(*right, {1600.0 / 900, false}, 1600, 900);
    CHECK(Near(across.x, at.x) && Near(across.y, at.y));
    // Ultrawide back buffers: a vertical lens spreads across the width, so the same
    // turn lands nearer the middle in pixels per width the wider the screen.
    const double tan30 = std::tan(30 * 3.14159265358979323846 / 180);
    for (const auto& [w, h] : {std::pair{5120.0, 1440.0}, std::pair{3440.0, 1440.0}}) {
        const view::marker::Pixel wide = view::marker::OnScreen(*right, {1.0, true}, w, h);
        CHECK(Near(wide.x, w / 2 - 0.5 * w * tan30 / (w / h)) && Near(wide.y, h / 2));
        // The same frame described by its horizontal half tangent lands in the same place.
        const view::marker::Pixel wideAcross = view::marker::OnScreen(*right, {w / h, false}, w, h);
        CHECK(Near(wideAcross.x, wide.x) && Near(wideAcross.y, wide.y));
    }
    // The head looking down puts the aim above the middle.
    const auto down = view::marker::AimInView({0, 0, 0}, {-20, 0, 0});
    CHECK(down && down->y > 0 && Near(down->x, 0) && view::marker::OnScreen(*down, {0.5, true}, 100, 100).y < 50);
    // A roll of the head turns where a turned aim lands about the middle.
    const auto rolled = view::marker::AimInView({0, 10, 0}, {0, 0, 90});
    CHECK(rolled && Near(rolled->x, 0) && std::fabs(rolled->y) > 0.1);
    // Turned past 90 degrees, the aim is behind the eye.
    CHECK(!view::marker::AimInView({0, 0, 0}, {0, 100, 0}));
    CHECK(view::marker::AimInView({0, 0, 0}, {0, 0, 0})->x == 0);
    // Leaned 10 cm right, what the aim hits 5 m ahead sits left of the middle
    // by the lean over the distance; seen from the clean eye it is the middle.
    const auto leaned = view::marker::PointInView({0, 10, 0}, {0, 0, 0}, {500, 0, 0});
    CHECK(leaned && Near(leaned->x, -10.0 / 500) && Near(leaned->y, 0));
    const auto clean = view::marker::PointInView({0, 0, 0}, {0, 0, 0}, {500, 0, 0});
    CHECK(clean && Near(clean->x, 0) && Near(clean->y, 0));
    // A 1920 x 1080 GUI canvas on a 32:9 picture: canvas x -101.7, where
    // Resident Evil 4 put its reticle with the head yawed 25 degrees, is
    // 1144.4 of 5120 pixels across the picture, so the lens is asked about
    // 0.2235 across, not a point left of the picture.
    view::marker::Pixel asked{};
    const auto still = [&asked](view::marker::Pixel uv) { return asked = uv; };
    const view::marker::Pixel kept = view::marker::ThroughPicture({-101.7, 540}, 1920, 1080, 32.0 / 9, still);
    CHECK(Near(asked.x * 5120, 1144.4, 0.1) && Near(asked.y, 0.5));
    CHECK(Near(kept.x, -101.7) && Near(kept.y, 540));
    // A lens pushing that point 0.0087 of the picture's width outward moves
    // the reticle 0.0087 x 5120 = 44.5 screen pixels, 33.4 canvas pixels.
    const auto outward = [](view::marker::Pixel uv) { return view::marker::Pixel{uv.x - 0.0087, uv.y}; };
    const view::marker::Pixel lensed = view::marker::ThroughPicture({-101.7, 540}, 1920, 1080, 32.0 / 9, outward);
    CHECK(Near(lensed.x, -101.7 - 0.0087 * 3840, 1e-6) && Near(lensed.y, 540));
    // At 16:9 the canvas is the picture: a quarter across is 0.25.
    view::marker::ThroughPicture({480, 270}, 1920, 1080, 16.0 / 9, still);
    CHECK(Near(asked.x, 0.25) && Near(asked.y, 0.25));
    // A turned and raised eye, the point straight along its view.
    const auto along = view::marker::PointInView({100, 50, 20}, {10, 45, 0},
                                                 {100 + 300 * std::cos(10 * 3.14159265358979323846 / 180) * std::cos(45 * 3.14159265358979323846 / 180),
                                                  50 + 300 * std::cos(10 * 3.14159265358979323846 / 180) * std::sin(45 * 3.14159265358979323846 / 180),
                                                  20 + 300 * std::sin(10 * 3.14159265358979323846 / 180)});
    CHECK(along && Near(along->x, 0) && Near(along->y, 0));
    // A point behind the eye, or level with it at the side, is not on screen.
    CHECK(!view::marker::PointInView({0, 0, 0}, {0, 0, 0}, {-100, 0, 0}));
    CHECK(!view::marker::PointInView({0, 0, 0}, {0, 0, 0}, {1, 100, 0}));
}

void TestGameFov() {
    std::printf("-- game fov\n");
    using ::cameraunlock::camera::FovAxis;
    namespace fov = ::cameraunlock::camera::fov;
    // 60 vertical is 90 horizontal at an aspect of tan(45) / tan(30) = sqrt(3), and back.
    CHECK(Near(fov::FromVertical(60, FovAxis::Horizontal, std::sqrt(3.0)), 90));
    CHECK(Near(fov::ToVertical(90, FovAxis::Horizontal, std::sqrt(3.0)), 60));
    CHECK(Near(fov::FromVertical(60, FovAxis::Vertical, 2.0), 60));
    // The game's un-zoomed FOV is drawn at the target, on the engine's axis.
    CHECK(Near(fov::Rescale(70, 70, 80, FovAxis::Vertical, 16.0 / 9), 80));
    CHECK(Near(fov::Rescale(90, 90, 60, FovAxis::Horizontal, std::sqrt(3.0)), 90));
    CHECK(Near(fov::Rescale(90, 90, 70, FovAxis::Horizontal, std::sqrt(3.0)), fov::FromVertical(70, FovAxis::Horizontal, std::sqrt(3.0))));
    // A zoomed view keeps its tangent ratio to the base: a 2x scope stays 2x.
    const double scoped = fov::Rescale(std::atan(std::tan(35 * 2 * fov::kHalfDegToRad) / 2) / fov::kHalfDegToRad, 70, 90,
                                       FovAxis::Vertical, 1.0);
    CHECK(Near(std::tan(scoped * fov::kHalfDegToRad), std::tan(45 * 2 * fov::kHalfDegToRad) / 2));
    // 0 for the target, or a value that is not an angle, leaves the game's own.
    CHECK(fov::Rescale(70, 70, 0, FovAxis::Vertical, 1.0) == 70);
    CHECK(fov::Rescale(70, 0, 90, FovAxis::Vertical, 1.0) == 70);
    CHECK(fov::Rescale(70, 70, 90, FovAxis::Vertical, 0) == 70);
    CHECK(std::isnan(fov::Rescale(std::nan(""), 70, 90, FovAxis::Vertical, 1.0)));
    // Never 179 or wider.
    CHECK(fov::Rescale(178, 60, 140, FovAxis::Vertical, 1.0) == 179.0);

    // The override: the game's own while GameFov is 0; at the target against the FOV drawn at
    // longest, with time spent aiming kept out of it.
    view::SetGameFov(0);
    view::FovOverride o("the test view", "");
    CHECK(o.DrawFor(0.1, 70, false, FovAxis::Vertical, 1.0) == 70);
    const std::uint32_t before = view::GameFovRevision();
    view::SetGameFov(90);
    CHECK(view::GameFovRevision() == before + 1);
    view::SetGameFov(90);
    CHECK(view::GameFovRevision() == before + 1);
    for (int i = 0; i < 100; ++i) o.DrawFor(0.1, 70, false, FovAxis::Vertical, 1.0);
    for (int i = 0; i < 300; ++i) o.DrawFor(0.1, 30, true, FovAxis::Vertical, 1.0);
    CHECK(Near(o.Base(), 70));
    CHECK(Near(o.DrawFor(0.1, 70, false, FovAxis::Vertical, 1.0), 90));
    const double sights = o.DrawFor(0.1, 30, true, FovAxis::Vertical, 1.0);
    CHECK(Near(std::tan(sights * fov::kHalfDegToRad) / std::tan(90 * fov::kHalfDegToRad),
               std::tan(30 * fov::kHalfDegToRad) / std::tan(70 * fov::kHalfDegToRad)));
    // The game's setting, where read, is the base.
    o.SetBase(80);
    CHECK(Near(o.DrawFor(0.1, 80, false, FovAxis::Vertical, 1.0), 90));
    // A view that changed shape forgets the FOV it was drawn at before.
    view::FovOverride reshaped("the view", "");
    for (int i = 0; i < 600; ++i) reshaped.DrawFor(0.1, 106.3, false, FovAxis::Horizontal, 16.0 / 9);
    reshaped.ResetReference();
    reshaped.DrawFor(0.1, 87.2, false, FovAxis::Horizontal, 8.0 / 9);
    CHECK(Near(reshaped.Base(), 87.25));
    // First person at its own fixed FOV: drawn at the target, kept out of the reference, and a
    // swoop between the game camera (60) and it (90) drawn at the target the whole way.
    view::FovOverride fp("the view", "");
    for (int i = 0; i < 100; ++i) fp.DrawFor(0.1, 60, false, FovAxis::Vertical, 1.0);
    const auto tanLerp = [&](double s) {
        const double a = std::tan(60 * fov::kHalfDegToRad), b = std::tan(90 * fov::kHalfDegToRad);
        return std::atan(a + s * (b - a)) / fov::kHalfDegToRad;
    };
    for (double share : {0.0, 0.01, 0.25, 0.5, 0.99, 1.0}) {
        fp.SetOwn(90, share);
        CHECK(Near(fp.DrawFor(0.016, tanLerp(share), false, FovAxis::Vertical, 1.0), 90));
    }
    for (int i = 0; i < 600; ++i) fp.DrawFor(0.1, 90, false, FovAxis::Vertical, 1.0);
    fp.SetOwn(0, 0);
    CHECK(Near(fp.Base(), 90));
    CHECK(Near(fp.DrawFor(0.1, 60, false, FovAxis::Vertical, 1.0), 90));
    CHECK(Near(fp.Base(), 60));
    // A first frame with nothing counted takes its own FOV as the base.
    view::FovOverride fresh("the view", "");
    CHECK(Near(fresh.DrawFor(0, 75, false, FovAxis::Horizontal, 16.0 / 9), fov::FromVertical(90, FovAxis::Horizontal, 16.0 / 9)));
    // Kept out of the reference with nothing counted yet (Metro Exodus's main menu, whose camera
    // zooms from 60 to 27 onto its buttons): the game's own FOV, not the target.
    view::FovOverride menu("the view", "");
    CHECK(menu.DrawFor(0.1, 60, true, FovAxis::Vertical, 1.0) == 60);
    CHECK(menu.DrawFor(0.1, 27, true, FovAxis::Vertical, 1.0) == 27);
    CHECK(Near(menu.DrawFor(0.1, 60, false, FovAxis::Vertical, 1.0), 90));
    // A profile that keeps the game's FOV (Mixtape's per-shot lens): the game's own at any
    // GameFov, zoomed or not, while the un-zoomed base is still learnt for zoom compensation.
    view::FovOverride kept("the view", "the FOV is set shot by shot");
    for (int i = 0; i < 100; ++i) CHECK(kept.DrawFor(0.1, 18, false, FovAxis::Vertical, 1.0) == 18);
    CHECK(kept.DrawFor(0.1, 9, true, FovAxis::Vertical, 1.0) == 9);
    CHECK(Near(kept.Base(), 18));
    kept.SetOwn(90, 1);
    CHECK(kept.DrawFor(0.1, 90, false, FovAxis::Vertical, 1.0) == 90);
    view::SetGameFov(0);

    // The config row reads (Trackers' constructor and Apply hand it to view::SetGameFov), and a
    // value outside 0..140 is refused: the row takes 0, the game's own.
    const std::wstring defaults = ScratchDir() + L"\\Defaults.ini";
    const std::wstring game = ScratchDir() + L"\\UniversalHeadTracking.gamefov.ini";
    WriteFile(defaults, "[View]\r\nGameFov=75\r\n");
    DeleteFileW(game.c_str());
    Config c = config::LoadAt(game, {}, cameraunlock::config::DefaultsFile::At(defaults));
    CHECK(Near(c.game_fov, 75));
    WriteFile(defaults, "[View]\r\nGameFov=0\r\n");
    c = config::LoadAt(game, {}, cameraunlock::config::DefaultsFile::At(defaults));
    CHECK(c.game_fov == 0);
    for (const char* bad : {"150", "-5", "wide"}) {
        WriteFile(defaults, std::string("[View]\r\nGameFov=") + bad + "\r\n");
        c = config::LoadAt(game, {}, cameraunlock::config::DefaultsFile::At(defaults));
        CHECK(c.game_fov == 0);
    }
}

// Every backend that reads EnableOnStartup must hand it to the shared toggle,
// which starts on, or tracking runs from the first frame and the first toggle
// press turns it off.
void TestEveryBackendAppliesEnableOnStartup() {
    std::printf("-- every backend applies EnableOnStartup\n");
    const std::regex applies(R"(SetTrackingEnabled\(\s*[A-Za-z_][\w.]*\.enable_on_startup\s*\))");
    // Judged a folder at a time: a backend that builds a second DLL keeps it in a folder of its
    // own (rage/src/iv, cry/src/cry1), and that DLL has to apply it as well.
    int reading = 0;
    for (const auto& backend : std::filesystem::directory_iterator(UHT_NATIVE_DIR)) {
        const std::filesystem::path src = backend.path() / "src";
        if (backend.path().filename() == "common" || !std::filesystem::is_directory(src)) continue;
        std::vector<std::filesystem::path> folders{src};
        for (const auto& entry : std::filesystem::recursive_directory_iterator(src))
            if (entry.is_directory()) folders.push_back(entry.path());
        for (const auto& folder : folders) {
            bool reads = false, applied = false;
            for (const auto& file : std::filesystem::directory_iterator(folder)) {
                const std::string ext = file.path().extension().string();
                if (ext != ".cpp" && ext != ".h") continue;
                std::ifstream in(file.path(), std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                reads = reads || text.find("enable_on_startup") != std::string::npos;
                applied = applied || std::regex_search(text, applies);
            }
            if (!reads) continue;
            ++reading;
            if (!applied)
                std::printf("FAIL %s reads enable_on_startup and never calls SetTrackingEnabled with it\n",
                            std::filesystem::relative(folder, UHT_NATIVE_DIR).generic_string().c_str());
            CHECK(applied);
        }
    }
    CHECK(reading > 0);
}

// [game] anticheat and the gates marked pvp: they hold unless the list is empty.
void TestPvpGates() {
    std::printf("-- pvp gates and [game] anticheat\n");
    const std::string gates =
        "[[gate]]\nkind = \"while_true\"\npath = \"versus\"\nreason = \"a versus match\"\npvp = true\n"
        "[[gate]]\nkind = \"while_true\"\npath = \"menu\"\n";
    const auto none = Read("schema = 1\n[game]\nanticheat = []\n" + gates);
    CHECK(none.anticheat && none.anticheat->empty());
    CHECK(none.gates.size() == 1 && none.gates[0].path == "menu" && !none.gates[0].pvp);
    CHECK(none.pvpGatesLifted == 1);
    CHECK(!profile::PvpGatesHold(none.anticheat));

    const auto missing = Read("schema = 1\n[game]\nname = \"G\"\n" + gates);
    CHECK(!missing.anticheat);
    CHECK(missing.gates.size() == 2 && missing.gates[0].pvp && missing.pvpGatesLifted == 0);
    CHECK(profile::PvpGatesHold(missing.anticheat));
    CHECK(Read("schema = 1\n" + gates).gates.size() == 2);

    const auto vac = Read("schema = 1\n[game]\nanticheat = [\"vac\", \"other\"]\n" + gates);
    CHECK(vac.anticheat && vac.anticheat->size() == 2 && (*vac.anticheat)[0] == "vac");
    CHECK(vac.gates.size() == 2 && vac.pvpGatesLifted == 0);

    for (const char* name : profile::kAntiCheats)
        CHECK(Read("schema = 1\n[game]\nanticheat = [\"" + std::string(name) + "\"]\n").anticheat->size() == 1);
    CHECK(Throws([] { Read("schema = 1\n[game]\nanticheat = [\"warden\"]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nanticheat = [\"VAC\"]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nanticheat = [\"vac\", \"vac\"]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nanticheat = \"vac\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nanticheat = [1]\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"x\"\npvp = \"yes\"\n"); }));
    CHECK(profile::AntiCheatProblem({"eac", "battleye"}).empty());
    CHECK(!profile::AntiCheatProblem({"easy"}).empty());

    // [game] crosshair, what a profile with no [reticle] says of the crosshair; its form only.
    Read("schema = 1\n[game]\ncrosshair = \"none: a car has no crosshair\"\n");
    Read("schema = 1\n[game]\ncrosshair = \"backend: native/red/src/crosshair.cpp: moves the widget\"\n");
    for (const char* bad : {"none:", "none:  ", "centre", "backend: x.cpp", "backend: : how", "backend: a b.cpp: how"})
        CHECK(Throws([&] { Read("schema = 1\n[game]\ncrosshair = \"" + std::string(bad) + "\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\ncrosshair = 1\n"); }));

    // [game] culling, how nothing the head turns to is culled; its form only.
    Read("schema = 1\n[game]\nculling = \"unproven: nobody has looked\"\n");
    Read("schema = 1\n[game]\nculling = \"proven: run x: head yaw +-60, Pitch +45\"\n");
    Read("schema = 1\n[game]\nculling = \"backend: native/criterion/src/cull.cpp: the record is moved\"\n");
    for (const char* bad : {"unproven:", "unproven:  ", "proven: looked fine", "proven: yaw 60", "proven: yaw 30, pitch 20", "fine", "backend: x.cpp",
                            "backend: a b.cpp: how", "none: x"})
        CHECK(Throws([&] { Read("schema = 1\n[game]\nculling = \"" + std::string(bad) + "\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nculling = 1\n"); }));

    // [game] weapon, how the held gun and arms are drawn; its form only.
    Read("schema = 1\n[game]\nweapon = \"none: a car\"\n");
    Read("schema = 1\n[game]\nweapon = \"world: run x: the gun moved with the wall\"\n");
    Read("schema = 1\n[game]\nweapon = \"backend: native/source/src/view_hook.cpp: turned by the FOV ratio\"\n");
    for (const char* bad : {"none:", "world:  ", "drifts", "backend: x.cpp", "backend: a b.cpp: how", "unproven: x"})
        CHECK(Throws([&] { Read("schema = 1\n[game]\nweapon = \"" + std::string(bad) + "\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nweapon = 1\n"); }));

    Read("schema = 1\n[game]\nonline_mode = \"Versus\"\n");
    // [game] prerelease, what is still wrong with a profile Headstart parks; never blank.
    Read("schema = 1\n[game]\nprerelease = \"the gun swings\"\n");
    CHECK(Throws([] { Read("schema = 1\n[game]\nprerelease = \"\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nprerelease = \"  \"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nprerelease = true\n"); }));

    // Any gate type with a pvp member, as the readers that keep their own use it.
    struct G {
        bool pvp;
    };
    std::vector<G> mixed{{true}, {false}, {true}};
    CHECK(profile::LiftPvpGates(profile::AntiCheat{std::vector<std::string>{"eac"}}, mixed) == 0 && mixed.size() == 3);
    CHECK(profile::LiftPvpGates(profile::AntiCheat{}, mixed) == 0 && mixed.size() == 3);
    CHECK(profile::LiftPvpGates(profile::AntiCheat{std::vector<std::string>{}}, mixed) == 2 && mixed.size() == 1 &&
          !mixed[0].pvp);
}

// [game] anticheat naming eac or battleye: the profile parses, but the finder
// refuses it as the game's profile, so the backend does not load.
void TestRefusedAntiCheat() {
    std::printf("-- eac and battleye stop the backend loading\n");
    using AC = profile::AntiCheat;
    CHECK(profile::RefusedAntiCheat(AC{}).empty());
    CHECK(profile::RefusedAntiCheat(AC{std::vector<std::string>{}}).empty());
    CHECK(profile::RefusedAntiCheat(AC{std::vector<std::string>{"vac", "punkbuster", "other"}}).empty());
    CHECK(profile::RefusedAntiCheat(AC{std::vector<std::string>{"eac"}}).find("Easy Anti-Cheat") != std::string::npos);
    CHECK(profile::RefusedAntiCheat(AC{std::vector<std::string>{"vac", "battleye"}}).find("has BattlEye") != std::string::npos);

    const std::wstring profiles = ScratchDir() + L"\\anticheat";
    CreateDirectoryW(profiles.c_str(), nullptr);
    WriteFile(profiles + L"\\eac.toml", "schema = 1\n[game]\nname = \"eac\"\nexe = \"EacGame.exe\"\nanticheat = [\"eac\"]\n");
    WriteFile(profiles + L"\\Be.toml", "schema = 1\n[game]\nname = \"be\"\nanticheat = [\"battleye\"]\n");
    WriteFile(profiles + L"\\vac.toml", "schema = 1\n[game]\nname = \"vac\"\nexe = \"Vac.exe\"\nanticheat = [\"vac\"]\n");
    const auto find = [&](const wchar_t* exe) { return profile::Find<profile::Shared<std::string>>(profiles, exe, ParseFile); };
    const auto refused = [&](const wchar_t* exe, const char* says) {
        try {
            find(exe);
        } catch (const std::exception& e) {
            const std::string what = e.what();
            return what.find(says) != std::string::npos && what.find("never runs") != std::string::npos;
        }
        return false;
    };
    // Every file is read to find these, the refused ones too.
    CHECK(find(L"Vac.exe")->name == "vac");
    CHECK(!find(L"Other.exe"));
    CHECK(refused(L"eacgame.EXE", "Easy Anti-Cheat"));  // by [game] exe
    CHECK(refused(L"Be.exe", "BattlEye"));          // by the file's stem

    // A start without anti-cheat: the guard decides, and the tests are not started by Headstart.
    const std::string start =
        "[game.no_anticheat]\nexe = \"Bin/uht_common_tests.exe\"\nskips = \"Launcher.exe\"\nevidence = \"e\"\nonline = \"o\"\n";
    const auto withStart = Read("schema = 1\n[game]\nname = \"g\"\nanticheat = [\"eac\"]\n" + start);
    CHECK(withStart.anticheat.start && withStart.anticheat.start->exe == "uht_common_tests.exe" &&
          withStart.anticheat.start->skips == "Launcher.exe");
    CHECK(!Read("schema = 1\n[game]\nname = \"g\"\nanticheat = [\"eac\"]\n").anticheat.start);
    // [game.direct_start] is Headstart's to read, so the backend takes it whole.
    CHECK(!Read("schema = 1\n[game]\nname = \"g\"\nanticheat = []\n[game.direct_start]\nexe = \"a.exe\"\nanything = 1\n").anticheat.start);
    CHECK(Throws([&] { Read("schema = 1\n[game]\nname = \"g\"\nanticheat = [\"vac\"]\n" + start); }));
    CHECK(Throws([&] { Read("schema = 1\n[game]\nname = \"g\"\n" + start); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nanticheat = [\"eac\"]\nno_anticheat = \"x\"\n"); }));
    CHECK(Throws([] { Read("schema = 1\n[game]\nanticheat = [\"eac\"]\n[game.no_anticheat]\nexe = \"a.exe\"\n"); }));
    CHECK(Throws([] {
        Read("schema = 1\n[game]\nname = \"g\"\nanticheat = [\"eac\"]\n[game.no_anticheat]\nexe = \"a.exe\"\nskips = \"b.exe\"\nskip = \"c.exe\"\n");
    }));
    CHECK(Throws([] {
        Read("schema = 1\n[game]\nname = \"g\"\nanticheat = [\"eac\"]\n[game.no_anticheat]\nexe = \"a.exe\"\nskips = \"Bin/\"\n");
    }));
    const auto guardSays = [&](const std::string& exe, const char* says) {
        try {
            profile::RefuseAntiCheat(Read("schema = 1\n[game]\nname = \"g\"\nanticheat = [\"eac\"]\n" +
                                          std::regex_replace(start, std::regex("uht_common_tests\\.exe"), exe))
                                         .anticheat,
                                     "g.toml");
        } catch (const std::exception& e) {
            if (std::string(e.what()).find(says) != std::string::npos) return true;
            std::printf("     said: %s\n", e.what());
        }
        return false;
    };
    CHECK(guardSays("Other.exe", "is for Other.exe, and this game is uht_common_tests.exe"));
    CHECK(guardSays("uht_common_tests.exe", "has no HEADSTART_STARTED_WITHOUT_ANTICHEAT=Launcher.exe"));
    // With Play's marker for another launcher, still refused; for this one, the parent is checked next.
    SetEnvironmentVariableA(anticheat::kStartedWithoutEnv, "Other.exe");
    CHECK(guardSays("uht_common_tests.exe", "has no HEADSTART_STARTED_WITHOUT_ANTICHEAT=Launcher.exe"));
    SetEnvironmentVariableA(anticheat::kStartedWithoutEnv, "launcher.EXE");
    CHECK(anticheat::StartedWithout() && anticheat::StartedWithoutSkips() == "launcher.EXE");
    // Wine may start a program run from Linux with no Windows parent, which the guard reads as closed.
    const bool orphan = test::UnderWine() && anticheat::Read(true).parent.empty();
    CHECK(guardSays("uht_common_tests.exe", orphan ? "whatever did has closed" : "not by HeadStart's Play"));
    // A game Play started without its anti-cheat never runs on a profile without that start, nor on defaults.
    CHECK(Throws([] { profile::RefuseAntiCheat(std::nullopt, "engine defaults"); }));
    CHECK(Throws([&] { profile::RefuseAntiCheat(Read("schema = 1\n[game]\nname = \"g\"\n").anticheat, "g.toml"); }));
    CHECK(Throws([&] { profile::RefuseAntiCheat(Read("schema = 1\n[game]\nname = \"g\"\nanticheat = []\n").anticheat, "g.toml"); }));
    SetEnvironmentVariableA(anticheat::kStartedWithoutEnv, nullptr);
    CHECK(!anticheat::StartedWithout());
    profile::RefuseAntiCheat(std::nullopt, "engine defaults");
    CHECK(!view::StoppedForAntiCheat());
}

void TestAntiCheatGuard() {
    std::printf("-- what rules out a game started without its anti-cheat\n");
    namespace ac = anticheat;
    ac::Facts clean;
    clean.modules = {"ReadyOrNotSteam-Win64-Shipping.exe", "EOSSDK-Win64-Shipping.dll", "KERNEL32.DLL"};
    clean.parent = "headstart.exe";
    for (const auto& [name, what] : ac::kServices) clean.services.emplace_back(name, ac::Service::Stopped);
    CHECK(ac::Problem(clean, "ReadyOrNot.exe").empty());
    ac::Facts cli = clean;
    cli.parent = "Headstart-CLI.exe";
    cli.services[0].second = ac::Service::NotInstalled;
    CHECK(ac::Problem(cli, "ReadyOrNot.exe").empty());

    for (const char* m : {"EasyAntiCheat_EOS.dll", "easyanticheat_x64.dll", "BEClient_x64.dll"}) {
        ac::Facts f = clean;
        f.modules.push_back(m);
        CHECK(ac::Running(f).find(std::string("is loaded in the game (") + m + ")") != std::string::npos);
        CHECK(ac::Problem(f, "ReadyOrNot.exe") == ac::Running(f));
    }
    for (std::size_t i = 0; i < clean.services.size(); ++i) {
        ac::Facts f = clean;
        f.services[i].second = ac::Service::NotStopped;
        CHECK(ac::Running(f).find("'s service " + f.services[i].first + " is running") != std::string::npos);
    }
    const auto by = [&](const char* parent) {
        ac::Facts f = clean;
        f.parent = parent;
        return ac::Problem(f, "ReadyOrNot.exe");
    };
    CHECK(by("ReadyOrNot.exe").find("its anti-cheat launcher") != std::string::npos);
    CHECK(by("start_protected_game.exe").find("which starts Easy Anti-Cheat") != std::string::npos);
    CHECK(by("Game_BE.exe").find("which starts BattlEye") != std::string::npos);
    CHECK(by("steam.exe").find("not by HeadStart's Play") != std::string::npos);
    CHECK(by("").find("whatever did has closed") != std::string::npos);
    CHECK(ac::ModuleAntiCheat("EOSSDK-Win64-Shipping.dll").empty());
    clean.processes = {"explorer.exe", "steam.exe", "ReadyOrNotSteam-Win64-Shipping.exe"};
    clean.drivers = {"ntoskrnl.exe", "dxgkrnl.sys"};
    CHECK(ac::Running(clean).empty());
    for (const char* p : {"EasyAntiCheat_EOS.exe", "start_protected_game.exe", "BEService_x64.exe", "Game_BE.exe"}) {
        ac::Facts f = clean;
        f.processes.push_back(p);
        CHECK(ac::Running(f).find(std::string("is running (") + p + ")") != std::string::npos);
    }
    for (const char* d : {"EasyAntiCheat_EOSSys.sys", "BEDaisy.sys"}) {
        ac::Facts f = clean;
        f.drivers.push_back(d);
        CHECK(ac::Running(f).find(std::string("'s driver ") + d + " is loaded") != std::string::npos);
    }

    // This process, read live.
    const ac::Facts live = ac::Read(true);
    bool kernel = false;
    for (const std::string& m : live.modules) kernel = kernel || _stricmp(m.c_str(), "kernel32.dll") == 0;
    CHECK(kernel);
    if (!(live.parent.empty() && test::SkippedUnderWine("this run has no Windows parent: Wine started it from Linux")))
        CHECK(!live.parent.empty());
    CHECK(live.services.size() == std::size(ac::kServices));
    CHECK(_stricmp(live.modules.front().c_str(), "uht_common_tests.exe") == 0);
    CHECK(live.processes.size() > 1 && live.drivers.size() > 1);
    // A list read from zeroed driver addresses repeats one name. Wine lists three drivers.
    CHECK(std::set<std::string>(live.drivers.begin(), live.drivers.end()).size() > (test::UnderWine() ? 2u : 10u));
    bool kernelDriver = false;
    for (const std::string& d : live.drivers) kernelDriver = kernelDriver || _stricmp(d.c_str(), "ntoskrnl.exe") == 0;
    CHECK(kernelDriver);
    const auto moduleList = [](const std::vector<std::pair<std::string, int>>& paths) {
        const std::size_t entry = 3 * sizeof(void*) + 16 + 256;
        std::vector<unsigned char> list(sizeof(void*) + paths.size() * entry);
        const unsigned long count = static_cast<unsigned long>(paths.size());
        std::memcpy(list.data(), &count, sizeof(count));
        for (std::size_t n = 0; n < paths.size(); ++n) {
            unsigned char* at = list.data() + sizeof(void*) + n * entry + 3 * sizeof(void*);
            const unsigned short nameAt = static_cast<unsigned short>(paths[n].second);
            std::memcpy(at + 14, &nameAt, sizeof(nameAt));
            std::memcpy(at + 16, paths[n].first.data(), paths[n].first.size());
        }
        return list;
    };
    const std::vector<unsigned char> two = moduleList({{"\\SystemRoot\\system32\\ntoskrnl.exe", 21}, {"\\x\\BEDaisy.sys", 3}});
    CHECK(ac::DriverNames(two) == (std::vector<std::string>{"ntoskrnl.exe", "BEDaisy.sys"}));
    CHECK(Throws([&] { ac::DriverNames(moduleList({})); }));
    CHECK(Throws([&] { ac::DriverNames(std::vector<unsigned char>(two.begin(), two.end() - 1)); }));
    CHECK(Throws([&] { ac::DriverNames(moduleList({{"", 0}})); }));
    CHECK(Throws([&] { ac::DriverNames(moduleList({{"\\x\\a.sys", 40}})); }));
}

// A part that keeps the aim off the head (aim_hold.h): one the profile asked for that is not in
// place is logged, and head tracking goes on (owner, 2026-12-02); one never asked for is never
// logged. Each change is logged once.
void TestAimPartIsLoggedAndTrackingGoesOn() {
    hold::ResetForTest();
    cameraunlock::UdpReceiver receiver;
    view::Session session(receiver);
    session.SetLocalSmoothing(0.0f);
    std::int64_t nowUs = 2'000'000'000;
    const sockaddr_in tracker = LoopbackTracker();
    view::PoseApplier applier(session, [&] { return nowUs; });
    const auto frame = [&] {
        nowUs += 16'667;
        const double packet[6] = {0, 0, 0, 30, 0, 0};
        Deliver(receiver, packet, tracker, nowUs);
        Vec3 location{};
        Rot rotation{0, 40, 0};
        applier.Compute(1, location, rotation, 0, [] { return std::string{}; }, {});
        return rotation.yaw;
    };
    // Runs a second of frames; whether the yaw ever left the turned view.
    const auto settle = [&] {
        bool left = false;
        for (int i = 0; i < 60; ++i) {
            const double yaw = frame();
            left = left || !Near(yaw, 70, 1e-3);
        }
        return left;
    };

    const std::wstring logFile = ScratchDir() + L"\\hold.log";
    cameraunlock::logging::Open(logFile);
    hold::Ready("pick");
    settle();
    CHECK(Near(frame(), 70, 1e-3));
    CHECK(hold::NotInPlace().empty());

    hold::Missing("crosshair", "the HUD was not found");
    hold::Missing("crosshair", "the HUD was not found");
    CHECK(hold::NotInPlace() == "the crosshair is not in place (the HUD was not found)");
    CHECK(!settle());

    hold::Ready("crosshair");
    hold::Ready("crosshair");
    CHECK(hold::NotInPlace().empty());
    CHECK(!settle());

    hold::Missing("crosshair", "the movie was unloaded");
    CHECK(!settle());
    hold::Require("aim");
    hold::Require("aim");
    hold::Ready("crosshair");
    CHECK(!settle());
    hold::Ready("aim");
    CHECK(!settle());

    // A brief miss ends by itself kBriefMs after its last call and logs only its first;
    // one already out by Missing stays out.
    for (int cycle = 0; cycle < 2; ++cycle) {
        const std::uint64_t from = GetTickCount64();
        hold::HoldBriefly("aim-trace", "the line check did not answer");
        hold::HoldBriefly("aim-trace", "the line check did not answer");
        bool brief = false;
        const bool out = !hold::NotInPlace(&brief).empty() && brief;
        // A busy machine can stop this thread for longer than the miss lasts.
        CHECK(out || GetTickCount64() - from >= hold::kBriefMs);
        CHECK(Near(frame(), 70, 1e-3));
        Sleep(static_cast<DWORD>(hold::kBriefMs + 50));
        CHECK(hold::NotInPlace().empty());
    }
    hold::Missing("crosshair", "the HUD was not found");
    hold::HoldBriefly("crosshair", "a frame went wrong");
    Sleep(static_cast<DWORD>(hold::kBriefMs + 50));
    CHECK(hold::NotInPlace() == "the crosshair is not in place (the HUD was not found)");
    hold::Ready("crosshair");
    // A part out briefly and then found missing for the same reason is out until Ready, and says so.
    hold::HoldBriefly("weapon-view", "the pass was not seen");
    hold::Missing("weapon-view", "the pass was not seen");
    Sleep(static_cast<DWORD>(hold::kBriefMs + 50));
    CHECK(hold::NotInPlace() == "the weapon-view is not in place (the pass was not seen)");
    hold::Ready("weapon-view");

    // A Retry puts the part out on a failure and tries it again after its wait, which doubles
    // when the part fails again soon after; it says on only once the part worked after a try.
    {
        // Waits of 1 s and 2 s, so a Sleep that overruns on a loaded machine stays well inside them.
        hold::Retry retry("crosshair", 1000);
        retry.Failed("a call threw");
        retry.Failed("a call threw");
        CHECK(retry.Held() && !hold::NotInPlace().empty());
        retry.Tick();
        CHECK(retry.Held());
        Sleep(1500);
        retry.Tick();
        CHECK(!retry.Held() && hold::NotInPlace().empty());
        retry.Worked();
        retry.Worked();
        retry.Failed("a call threw");
        Sleep(1500);
        retry.Tick();
        CHECK(retry.Held());
        Sleep(1000);
        retry.Tick();
        CHECK(!retry.Held() && hold::NotInPlace().empty());
    }

    // An install that finds nothing or throws leaves the part out with tracking on, and never
    // throws on: a backend that let it through stopped tracking for the whole run.
    {
        bool ran = false;
        CHECK(!hold::InstallOrMissing("aim", "the fire routine was not found", [&] { ran = true; }));
        CHECK(!ran && hold::NotInPlace() == "the aim is not in place (the fire routine was not found)");
        CHECK(!settle());
        CHECK(hold::InstallOrMissing("aim", "", [&] { ran = true; }));
        CHECK(ran && hold::NotInPlace().empty());
        CHECK(!hold::InstallOrMissing("aim", "", [] { throw std::runtime_error("the hook did not go in"); }));
        CHECK(hold::NotInPlace() == "the aim is not in place (the hook did not go in)");
        CHECK(!settle());
        hold::Ready("aim");
    }

    // One that waits is out with no feature line, the line the player's warning comes from,
    // until it has waited too long for the same thing.
    hold::Waiting("light-follow", "the world is not built");
    hold::Waiting("light-follow", "the world is not built");
    CHECK(hold::NotInPlace() == "the light-follow is not in place (the world is not built)");
    CHECK(!settle());
    hold::Ready("light-follow");
    CHECK(hold::NotInPlace().empty());
    hold::Waiting("light-follow", "the asset is not loaded");
    hold::Waiting("light-follow", "the asset is not loaded", 0);
    hold::Waiting("light-follow", "the asset is not loaded", 0);
    hold::Ready("light-follow");

    // A part out of place leaves the game's own gate to decide the view, and its reason is the one logged.
    hold::Missing("aim", "the shot hook was not found");
    {
        Vec3 location{};
        Rot rotation{0, 40, 0};
        bool asked = false;
        applier.Compute(1, location, rotation, 0, [&asked] { asked = true; return std::string("a menu is open"); }, {});
        CHECK(asked);
    }
    hold::Ready("aim");
    cameraunlock::logging::Close();

    const std::string log = ReadText(logFile);
    const auto count = [&log](const std::string& line) {
        int n = 0;
        for (std::size_t at = log.find(line); at != std::string::npos; at = log.find(line, at + 1)) ++n;
        return n;
    };
    CHECK(count("aim part: pick") == 0);
    CHECK(count("aim part: light-follow waits (the world is not built); head tracking goes on without it") == 1);
    CHECK(count("feature: light-follow off: the world is not built") == 0);
    CHECK(count("aim part: light-follow waits (the asset is not loaded); head tracking goes on without it") == 1);
    CHECK(count("feature: light-follow off: the asset is not loaded") == 1);
    CHECK(count("feature: light-follow on") == 2);
    CHECK(count("aim part: crosshair not in place (the HUD was not found); head tracking goes on without it") == 2);
    CHECK(count("feature: crosshair off: the HUD was not found") == 2);
    CHECK(count("aim part: crosshair in place") == 3);
    CHECK(count("aim part: crosshair tried again") == 2);
    CHECK(count("aim part: crosshair not in place (a call threw; tried again after 1000 ms)") == 1);
    CHECK(count("aim part: crosshair not in place (a call threw; tried again after 2000 ms)") == 1);
    CHECK(count("aim part: crosshair not in place (the movie was unloaded); head tracking goes on without it") == 1);
    CHECK(count("aim part: aim not in place (not installed yet); head tracking goes on without it") == 1);
    CHECK(count("aim part: aim in place") == 4);
    CHECK(count("feature: crosshair on") == 4);
    CHECK(count("feature: aim on") == 4);
    CHECK(count("aim part: aim-trace not in place (the line check did not answer; out again on each frame it is missing, which is not logged)") == 1);
    CHECK(count("aim part: aim-trace in place") == 0);
    CHECK(count("view: clean view, the ") == 0);
    CHECK(count("aim part: weapon-view not in place (the pass was not seen); head tracking goes on without it") == 1);
    CHECK(count("feature: weapon-view off: the pass was not seen") == 1);
    CHECK(count("feature: weapon-view on") == 1);
    CHECK(count("aim part: crosshair not in place (a frame went wrong)") == 0);
    CHECK(count("view: clean view, a menu is open") == 1);
    hold::ResetForTest();
}

// Anti-cheat found while loaded keeps tracking off whatever the toggle says. Run last: it never clears.
void TestStopForAntiCheat() {
    std::printf("-- anti-cheat found running stops tracking for good\n");
    view::SetTrackingEnabled(true);
    CHECK(view::TrackingEnabled());
    view::StopForAntiCheat();
    CHECK(!view::TrackingEnabled() && view::StoppedForAntiCheat());
    view::SetTrackingEnabled(true);
    CHECK(!view::TrackingEnabled());
}

// Renames `tmp` over `path` as Headstart's write_checked does: a rename refused because the file
// is held open for a moment (a virus scanner looking at the file just renamed into place) is
// tried again for up to a second.
void RenameLikeHeadstart(const std::wstring& tmp, const std::wstring& path) {
    for (int waited = 0;; waited += 10) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
        const DWORD error = GetLastError();
        if ((error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) || waited >= 1000) {
            std::printf("   MoveFileExW failed with Windows error %lu\n", error);
            CHECK(false);
            return;
        }
        Sleep(10);
    }
}

// Puts `text` at `path` the way Headstart does: a temporary beside it, renamed over it.
void WriteLikeHeadstart(const std::wstring& path, const std::string& text) {
    const std::wstring tmp = path + L".tmp-test";
    WriteFile(tmp, text);
    RenameLikeHeadstart(tmp, path);
}

FILETIME LastWriteTime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    CHECK(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) != 0);
    return data.ftLastWriteTime;
}

// WriteLikeHeadstart with the write landing in the same clock tick as the one before it: Windows
// stamps both with one time, so only the bytes say the file changed.
void WriteLikeHeadstartSameTick(const std::wstring& path, const std::string& text) {
    const FILETIME before = LastWriteTime(path);
    const std::wstring tmp = path + L".tmp-test";
    WriteFile(tmp, text);
    const HANDLE h = CreateFileW(tmp.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(SetFileTime(h, nullptr, nullptr, &before) != 0);
    CloseHandle(h);
    RenameLikeHeadstart(tmp, path);
    const FILETIME after = LastWriteTime(path);
    CHECK(CompareFileTime(&before, &after) == 0);
}

void TestLiveEdits() {
    std::printf("-- live edits: HeadStart's change reaches the running game at once, the keys and the light included\n");
    // Trackers::Apply sets these process-wide; later groups get them back as they were.
    const float light = view::LightMultiplier();
    const AimMode aimMode = view::AimMode();
    const bool worldSpaceYaw = view::WorldSpaceYaw();
    const bool collision = view::CollisionEnabled();
    const float release = view::CollisionReleaseSmoothing();
    const int freshness = view::DataFreshnessMs();

    const std::wstring dir = ScratchDir() + L"\\live";
    const std::wstring games = dir + L"\\games";
    const std::wstring fleet = dir + L"\\CameraUnlock";
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW(games.c_str(), nullptr);
    CreateDirectoryW(fleet.c_str(), nullptr);
    const std::wstring game = games + L"\\Game.ini";
    const std::wstring defaults = fleet + L"\\Defaults.ini";
    const std::wstring logFile = dir + L"\\live.log";
    const std::string head = "[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=6100\r\n";
    cameraunlock::logging::Open(logFile);
    WriteFile(defaults, "[Light]\r\nLightMultiplier=1.5\r\n");
    WriteFile(game, head);
    const Config c = config::LoadAt(game, {}, cfg::DefaultsFile::At(defaults));
    CHECK(c.udp_port == 6100 && Near(c.light.multiplier, 1.5));

    const std::vector<std::wstring> folders = config::WatchedFolders();
    CHECK(folders.size() == 2 && folders[0] == games && folders[1] == fleet);
    {
        view::Trackers trackers(c);
        CHECK(Near(view::LightMultiplier(), 1.5));

        std::mutex lock;
        std::condition_variable woke;
        int applied = 0;
        int heard = 0;
        Config last;
        // A listener runs after the watcher's own apply, with the same config.
        config::Listen([&](const Config& read) {
            std::lock_guard<std::mutex> held(lock);
            ++heard;
            CHECK(read.light.multiplier == last.light.multiplier && read.udp_port == last.udp_port);
        });
        config::Watch([&](const Config& read) {
            trackers.Apply(read);
            std::lock_guard<std::mutex> held(lock);
            last = read;
            ++applied;
            woke.notify_all();
        });
        CHECK(Throws([&] { config::Watch([](const Config&) {}); }));
        // Waits for the watcher's next apply after `count`; the time it took. The bound only keeps
        // a lost edit from hanging the run, so it is far past any machine load.
        const auto waitFor = [&](int count) {
            const auto from = std::chrono::steady_clock::now();
            std::unique_lock<std::mutex> held(lock);
            CHECK(woke.wait_for(held, std::chrono::seconds(20), [&] { return applied > count; }));
            return static_cast<long long>(
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count());
        };
        const auto count = [&] {
            std::lock_guard<std::mutex> held(lock);
            return applied;
        };

        // Another game's file in the same folder wakes the watcher and applies nothing.
        WriteLikeHeadstart(games + L"\\Other.ini", head);
        Sleep(200);
        CHECK(count() == 0);

        // A drag of the light's slider: each step reaches the game. The watcher has no poll: it
        // reads when a change notification wakes it, and again on a short timer only while the
        // file it was woken for has not settled. How soon is printed, not checked: on a loaded
        // machine that is whatever the scheduler gives.
        for (int step = 0; step < 5; ++step) {
            const double value = 1.6 + step * 0.4;
            char row[64];
            std::snprintf(row, sizeof row, "[Light]\r\nLightMultiplier=%.1f\r\n", value);
            const int before = count();
            WriteLikeHeadstart(game, head + row);
            const long long ms = waitFor(before);
            std::printf("   step %d applied after %lld ms\n", step, ms);
            CHECK(Near(view::LightMultiplier(), value));
        }
        // Defaults.ini, in its own folder, is watched too: a row the game's file leaves alone follows it.
        {
            const int before = count();
            WriteLikeHeadstart(defaults, "[Light]\r\nLightMultiplier=0\r\n[Position]\r\nCollisionEnabled=false\r\n");
            waitFor(before);
            CHECK(Near(view::LightMultiplier(), 3.2) && !view::CollisionEnabled());
        }
        // UdpPort keeps the port read at load, and the log says so once per change.
        for (int i = 0; i < 2; ++i) {
            const int before = count();
            WriteLikeHeadstart(game, std::string("[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=6200\r\n[Light]\r\nLightMultiplier=") +
                                      (i == 0 ? "2.0" : "2.5") + "\r\n");
            waitFor(before);
            std::lock_guard<std::mutex> held(lock);
            CHECK(last.udp_port == 6100);
        }
        CHECK(Near(view::LightMultiplier(), 2.5));
        // A slider's last value written in the same clock tick as the one before it carries the
        // same write time, and still reaches the game: the game's file, then Defaults.ini.
        {
            const int before = count();
            WriteLikeHeadstartSameTick(game, std::string("[CameraUnlock]\r\nConfigFormat=1\r\n[Network]\r\nUdpPort=6200\r\n[Light]\r\nLightMultiplier=2.7\r\n"));
            waitFor(before);
            CHECK(Near(view::LightMultiplier(), 2.7));
        }
        {
            const int before = count();
            WriteLikeHeadstartSameTick(defaults, "[Light]\r\nLightMultiplier=0\r\n[Position]\r\nCollisionEnabled=true\r\n");
            waitFor(before);
            CHECK(view::CollisionEnabled() && Near(view::LightMultiplier(), 2.7));
        }
        config::StopWatching();
        CHECK(Throws([] { config::StopWatching(); }));
        std::lock_guard<std::mutex> held(lock);
        CHECK(heard == applied && applied == 10);
    }

    // A key list that changed, counted only where the game binds it.
    Config a;
    Config b = a;
    CHECK(!hotkeys::KeysDiffer(a, b, true, true));
    b.true_free_look_key_name = "F7";
    CHECK(hotkeys::KeysDiffer(a, b, true, false) && !hotkeys::KeysDiffer(a, b, false, false));
    b = a;
    b.first_person_key_name = "F8";
    CHECK(hotkeys::KeysDiffer(a, b, false, true) && !hotkeys::KeysDiffer(a, b, true, false));
    b = a;
    b.toggle_key_name = "F9";
    CHECK(hotkeys::KeysDiffer(a, b, false, false));

    cameraunlock::logging::Close();
    const std::string log = ReadText(logFile);
    CHECK(Has(log, "config: watching for edits, applied as they land"));
    CHECK(Has(log, "light: carried lights now turn 2.40x the head's turn"));
    std::size_t port = 0;
    for (std::size_t at = log.find("config: UdpPort is now 6200"); at != std::string::npos;
         at = log.find("config: UdpPort is now 6200", at + 1))
        ++port;
    CHECK(port == 1);
    CHECK(!Has(log, "config: FrameRateUnlock is now"));
    // Eight rereads that all found LightMultiplier and UdpPort set in the game's file say so once,
    // not once per edit: a dragged slider would otherwise fill the log with the same summary.
    std::size_t own = 0;
    for (std::size_t at = log.find("Defaults.ini does not change them: UdpPort, LightMultiplier."); at != std::string::npos;
         at = log.find("Defaults.ini does not change them: UdpPort, LightMultiplier.", at + 1))
        ++own;
    CHECK(own == 1);

    view::SetLightMultiplier(light);
    view::SetAimMode(aimMode);
    view::SetWorldSpaceYaw(worldSpaceYaw);
    view::SetCollision(collision, release);
    view::SetDataFreshnessMs(freshness);
}

}  // namespace

// A group that throws counts as one failure and the next group still runs.
void Group(const char* name, void (*f)()) {
    try {
        f();
    } catch (const std::exception& e) {
        ++test::g_checks;
        ++test::g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

namespace wm = ::cameraunlock::camera::viewmodel_matrix;

// A world-to-eye view looking along `yaw` (degrees, about +z) and `pitch` from
// `eye`, OpenGL's way: x right, y up, -z forward, turned about its forward by
// `roll`. With `mirrored`, world x is mirrored first, as Cube's viewmatrix does.
wm::Mat GlView(const wm::Vec& eye, double yaw, double pitch, double roll = 0, bool mirrored = false) {
    const double d = 3.14159265358979323846 / 180;
    const double cy = std::cos(yaw * d), sy = std::sin(yaw * d), cp = std::cos(pitch * d), sp = std::sin(pitch * d);
    const wm::Vec f = {cy * cp, sy * cp, sp};
    const wm::Vec r = {sy, -cy, 0};
    const wm::Vec u = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const double cr = std::cos(roll * d), sr = std::sin(roll * d);
    const wm::Vec r2 = {r[0] * cr + u[0] * sr, r[1] * cr + u[1] * sr, r[2] * cr + u[2] * sr};
    const wm::Vec u2 = {u[0] * cr - r[0] * sr, u[1] * cr - r[1] * sr, u[2] * cr - r[2] * sr};
    wm::Vec rows[3] = {r2, u2, {-f[0], -f[1], -f[2]}};
    if (mirrored)
        for (wm::Vec& row : rows) row[0] = -row[0];
    wm::Mat m{};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m[j * 4 + i] = rows[i][j];
        m[12 + i] = -(rows[i][0] * eye[0] + rows[i][1] * eye[1] + rows[i][2] * eye[2]);
    }
    m[15] = 1;
    return m;
}

constexpr double kNear = 0.54, kFar = 1024, kAspect = 16.0 / 9;

// An OpenGL perspective: vertical half-angle tangent `t`, the engine's aspect, near and far.
wm::Mat Perspective(double t) {
    wm::Mat p{};
    p[0] = 1 / (t * kAspect);
    p[5] = 1 / t;
    p[10] = (kFar + kNear) / (kNear - kFar);
    p[11] = -1;
    p[14] = 2 * kFar * kNear / (kNear - kFar);
    return p;
}

// How far from the eye the engine sets the point it reads back.
const double kReach = 4 * std::sqrt(kAspect);

using Homogeneous = std::array<double, 4>;

Homogeneous Through(const wm::Mat& m, const Homogeneous& p) {
    Homogeneous out{};
    for (int r = 0; r < 4; ++r) out[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r] * p[3];
    return out;
}

// Where the engine reads the muzzle back to, as core viewmodel_matrix.h's MuzzleShare has it: the
// pixel the weapon's pass draws `muzzle` on through `view`, taken back into the world on
// the near plane through `inverseViewProjection`, and the point kReach from `eye` on the
// line to it. Through an inverse whose eye is `eye` the plane chosen makes no difference.
wm::Vec ReadBack(const wm::Mat& view, const wm::Mat& inverseViewProjection, double tanWeapon, const wm::Vec& muzzle, const wm::Vec& eye) {
    const Homogeneous drawn = Through(wm::Mul(Perspective(tanWeapon), view), {muzzle[0], muzzle[1], muzzle[2], 1});
    const Homogeneous world = Through(inverseViewProjection, {drawn[0] / drawn[3], drawn[1] / drawn[3], -1, 1});
    wm::Vec ray{};
    for (int i = 0; i < 3; ++i) ray[i] = world[i] / world[3] - eye[i];
    const double length = std::hypot(ray[0], ray[1], ray[2]);
    wm::Vec point{};
    for (int i = 0; i < 3; ++i) point[i] = eye[i] + ray[i] * kReach / length;
    return point;
}

std::pair<double, double> ScreenOf(const wm::Mat& proj, const wm::Mat& view, const wm::Vec& p) {
    const wm::Vec e = wm::Apply(view, p);
    double c[4];
    for (int r = 0; r < 4; ++r) c[r] = proj[r] * e[0] + proj[4 + r] * e[1] + proj[8 + r] * e[2] + proj[12 + r];
    return {c[0] / c[3], c[1] / c[3]};
}

double Distance(const wm::Vec& a, const wm::Vec& b) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

void TestWeaponMatrix() {
    constexpr double kDeg = 3.14159265358979323846 / 180;
    const double tanWorld = std::tan(67.7 / 2 * kDeg), tanTags = std::tan(35 * kDeg);
    const double k = tanWorld / tanTags;

    for (const bool mirrored : {false, true}) {
        const wm::Vec eye = {100, 200, 50};
        const wm::Mat clean = GlView(eye, 30, -10, 0, mirrored);
        const wm::Vec at = wm::Eye(clean);
        CHECK(Near(at[0], 100, 1e-9) && Near(at[1], 200, 1e-9) && Near(at[2], 50, 1e-9));
        bool same = true;
        const wm::Mat unchanged = wm::WeaponView(clean, clean, k, 0.3);
        for (int i = 0; i < 16; ++i) same = same && Near(unchanged[i], clean[i], 1e-9);
        CHECK(same);

        // A muzzle a hand's width in front of the eye, and one beyond the
        // engine's reach as Red Eclipse's model puts it (an eye share of 2.7
        // measured in game); the head turned, rolled and leaned 10 cm (0.8
        // units) sideways.
        for (const wm::Vec& muzzleEye : {wm::Vec{0.35, -0.3, -0.9}, wm::Vec{3.5, -2.5, -13}}) {
            const bool beyond = muzzleEye[2] < -10;
            const wm::Vec muzzle = wm::Apply(wm::Inverse(clean), muzzleEye);
            const wm::Vec leaned = wm::Apply(wm::Inverse(clean), {0.8, 0.1, -0.2});
            const wm::Mat drawn = GlView(leaned, 55, 8, 12, mirrored);
            const wm::Mat proj = Perspective(tanWorld);
            const wm::Mat drawnInverse = wm::Inverse(wm::Mul(proj, drawn));

            const wm::Vec stock = ReadBack(clean, wm::Inverse(wm::Mul(proj, clean)), tanTags, muzzle, eye);
            // Through the drawn view the read-back lands far off, which is the bug.
            const wm::Vec moved = ReadBack(drawn, drawnInverse, tanTags, muzzle, eye);
            CHECK(Distance(moved, stock) > 0.5);
            const wm::Vec held = ReadBack(clean, wm::CleanInverse(clean, drawn, drawnInverse), tanTags, muzzle, eye);
            CHECK(Distance(held, stock) < 1e-6);

            // The pass draws the muzzle on the pixel of the read-back point in the
            // drawn world, through the turn and the lean.
            const std::optional<double> share = wm::MuzzleShare(clean, muzzle, stock);
            CHECK(share && *share > 0 && (beyond ? *share > 1 : *share < 1));
            CHECK(!wm::MuzzleShare(clean, stock, stock));
            if (!share) continue;
            const wm::Mat pass = wm::WeaponView(clean, drawn, k, *share);
            const auto [gx, gy] = ScreenOf(Perspective(tanTags), pass, muzzle);
            const auto [wx, wy] = ScreenOf(proj, drawn, stock);
            CHECK(Near(gx, wx, 1e-9) && Near(gy, wy, 1e-9));
            // At the clean eye the head's lean is gone from the gun; at the drawn
            // eye it is all there.
            const auto [cx, cy] = ScreenOf(Perspective(tanTags), wm::WeaponView(clean, GlView(leaned, 30, -10, 0, mirrored), k, 0), muzzle);
            const auto [sx, sy] = ScreenOf(Perspective(tanTags), clean, muzzle);
            CHECK(Near(cx, sx, 1e-9) && Near(cy, sy, 1e-9));
            // The far end of the clean aim is drawn on the crosshair, where the
            // drawn world shows the aim.
            const wm::Vec aim = wm::Apply(wm::Inverse(clean), {0, 0, -1e6});
            const auto [ax, ay] = ScreenOf(Perspective(tanTags), pass, aim);
            const auto [fx, fy] = ScreenOf(proj, drawn, aim);
            CHECK(Near(ax, fx, 1e-5) && Near(ay, fy, 1e-5));
        }
    }
    CHECK(Throws([] { wm::Inverse(wm::Mat{}); }));
}

int main() {
    Group("pose composition", TestPoseComposition);
    Group("rotation on the view's axes", TestRotationOnAxes);
    Group("the applier on the view's axes", TestApplierOnAxes);
    Group("a pose computed ahead is laid on the frame's own view and kept out of its walls", TestApplyLastOnTheFramesView);
    Group("a hitch drops the walls the lean met before it", TestLeanForgetsWallsAcrossAHitch);
    Group("the lean's world query is logged when it fails and when it runs again", TestLeanQueryFailureAndRecoveryAreLogged);
    Group("a lean contact that comes and goes is logged once it holds", TestLeanContactThatComesAndGoesIsLoggedOnceItHolds);
    Group("the settled pose is logged at most once a minute in release, and each time in a dev build", TestHowOftenTheSettledPoseIsLogged);
    Group("a still camera follows the head, and a quiet tracker eases back to the middle", TestStillCameraFollowsHead);
    Group("zoom reference", TestZoomReference);
    Group("swoop", TestSwoop);
    Group("the glass of a profile", TestGlassProfile);
    Group("shared profile", TestSharedProfile);
    Group("pvp gates", TestPvpGates);
    Group("refused anti-cheat", TestRefusedAntiCheat);
    Group("anti-cheat guard", TestAntiCheatGuard);
    Group("profile by product and files", TestProfileByProductAndFiles);
    Group("mixed-script folder", TestMixedScriptFolder);
    Group("config layers", TestConfigLayers);
    Group("first person key", TestFirstPersonKey);
    Group("frame-rate unlock", TestFrameRateUnlock);
    Group("fxaa", TestFxaa);
    Group("mirrors", TestMirrorsEnabled);
    Group("widescreen", TestWidescreen);
    Group("cutscene tracking", TestCutsceneTracking);
    Group("app fixtures", TestAppFixtures);
    Group("game paths", TestGamePaths);
    Group("smoothing rows", TestSmoothingRows);
    Group("live edits", TestLiveEdits);
    Group("aim modes", TestAimModes);
    Group("a centred head is posed", TestCentredHeadIsPosed);
    Group("zoom scale", TestZoomScale);
    Group("zoom with first person", TestFirstPersonZoom);
    Group("a frame that a VR headset turns", TestStanding);
    Group("game fov", TestGameFov);
    Group("eye relief", TestForwardStop);
    Group("rig eases with a gate", TestRigEasesWithGate);
    Group("a gate opening mid-ease", TestGateOpensMidEase);
    Group("a gate on a camera cut", TestGateAtCutDrops);
    Group("aim marker", TestAimMarker);
    Group("weapon matrix", TestWeaponMatrix);
    Group("enable on startup", TestEveryBackendAppliesEnableOnStartup);
    Group("a part that keeps the aim off the head is logged when it is not in place, and tracking goes on", TestAimPartIsLoggedAndTrackingGoesOn);
    Group("stop for anti-cheat", TestStopForAntiCheat);
    Group("removing the scratch directory", [] { std::filesystem::remove_all(Scratch()); });
    return test::Tally();
}
