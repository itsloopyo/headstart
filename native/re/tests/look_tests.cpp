// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdio>
#include <string>

#include "check.h"
#include "look.h"
#include "re_frame.h"
#include "said.h"

namespace {

void Check(bool ok, const std::string& what) {
    ++uht::test::g_checks;
    if (!ok) {
        ++uht::test::g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

bool Near(double a, double b, double tol = 1e-3) { return std::fabs(a - b) <= tol; }

constexpr double kDegPerRad = 57.29577951308232;

using uht::re::look::AngleMap;
using uht::re::look::MouseScale;

void TestAngleMapRadians() {
    // A yaw field in radians whose camera looks the other way round, 30 degrees on.
    AngleMap map(10.0);
    const auto world = [](double field) { return std::remainder(-field * kDegPerRad + 30.0, 360.0); };
    map.Add(0.1, world(0.1));
    Check(!map.Known() && !map.Failed(), "one sample decides nothing");
    map.Add(0.12, world(0.12));
    Check(!map.Known(), "two samples a degree apart decide nothing");
    map.Add(1.4, world(1.4));
    Check(map.Known() && Near(map.Scale(), -kDegPerRad) && Near(map.Offset(), 30.0, 1e-6), "a radian field turned the other way is found");
    Check(Near(map.ToField(map.ToWorld(0.7)), 0.7, 1e-9), "ToField undoes ToWorld");
}

void TestAngleMapWraps() {
    // A degree field read across the wrap at 180.
    AngleMap map(10.0);
    map.Add(170.0, -175.0);
    map.Add(-170.0, -155.0);
    Check(map.Known() && Near(map.Scale(), 1.0) && Near(std::remainder(map.Offset() - 15.0, 360.0), 0.0, 1e-6),
          "a degree field is found across the wrap");
}

void TestAngleMapFails() {
    // A camera that turns half as far as the field: no scale fits.
    AngleMap map(10.0);
    map.Add(0.0, 0.0);
    map.Add(0.5, 0.5 * kDegPerRad * 0.5);
    Check(!map.Failed() && !map.Known(), "two samples that fit no scale wait for more");
    for (int i = 2; i < 8; ++i) map.Add(0.3 * i, 0.3 * i * kDegPerRad * 0.5);
    Check(map.Failed() && !map.Known(), "a field the camera does not follow is refused after eight samples");
}

void TestAngleMapDropsOneOutlier() {
    // A degree field, with one sample taken as the camera settled 5 degrees off.
    AngleMap map(10.0);
    map.Add(0.0, 40.0);
    map.Add(20.0, 65.0);
    map.Add(-10.0, 30.0);
    map.Add(5.0, 45.0);
    Check(!map.Known() && !map.Failed(), "a misfit among four samples is not yet a failure");
    map.Add(30.0, 70.0);
    Check(map.Known() && Near(map.Scale(), 1.0) && Near(map.Offset(), 40.0, 1e-6), "the field is found from the samples that agree");
}

void TestMouseScale() {
    MouseScale scale;
    const double perCount = 0.002;
    const double frame = 1.0 / 60;
    for (int turn = 0; turn < 3; ++turn) {
        // 10 frames of 30 counts, the game easing its turn out over the
        // frames after (half of what is left each frame), then still.
        double owed = 0;
        for (int i = 0; i < 60; ++i) {
            const double counts = i < 10 ? (turn % 2 ? -30.0 : 30.0) : 0.0;
            owed += counts * perCount;
            const double response = owed * 0.5;
            owed -= response;
            scale.Frame(counts, std::fabs(response) < 1e-9 ? 0.0 : response, frame);
        }
        for (int i = 0; i < 30; ++i) scale.Frame(0, 0, frame);
        if (turn < 2) Check(!scale.Known(), "fewer than three turns decide nothing");
    }
    Check(scale.Known() && Near(scale.PerCount(), perCount, perCount * 0.01), "the game's turn for a count is learnt through its easing");
    Check(scale.Turns() == 3, "each turn counted once");
    // The player doubles the game's mouse speed.
    for (int turn = 0; turn < 3; ++turn) {
        if (turn == 2) Check(Near(scale.PerCount(), perCount, perCount * 0.01), "two turns at a new speed leave the old one");
        for (int i = 0; i < 10; ++i) scale.Frame(turn % 2 ? -30.0 : 30.0, (turn % 2 ? -30.0 : 30.0) * perCount * 2, frame);
        for (int i = 0; i < 30; ++i) scale.Frame(0, 0, frame);
    }
    Check(Near(scale.PerCount(), perCount * 2, perCount * 0.01), "a new mouse speed is followed from its third turn");
    // A turn cut off by a break is forgotten, not finished later.
    MouseScale cut;
    for (int i = 0; i < 10; ++i) cut.Frame(30.0, 30.0 * perCount, frame);
    cut.Reset();
    for (int i = 0; i < 30; ++i) cut.Frame(0, 0, frame);
    Check(cut.Turns() == 0, "a reset drops the turn under way");
}

void TestMouseScaleSkipsBackAndForth() {
    MouseScale scale;
    for (int turn = 0; turn < 5; ++turn) {
        for (int i = 0; i < 20; ++i) scale.Frame(i % 2 ? 40.0 : -40.0, i % 2 ? 0.08 : -0.08, 0.016);
        for (int i = 0; i < 30; ++i) scale.Frame(0, 0, 0.016);
    }
    Check(scale.Turns() == 0 && !scale.Known(), "a mouse shaken both ways is no measure");
}

void TestWrapAndLimit() {
    using uht::re::look::LimitTurn;
    using uht::re::look::Wrap;
    Check(Near(Wrap(190.0, 360.0), -170.0) && Near(Wrap(-3.5, 6.283185307179586), 2.783185307179586), "Wrap brings an angle within half a period");
    Check(Near(LimitTurn(90.0, 0.01, 720.0), 7.2) && Near(LimitTurn(-3.0, 0.01, 720.0), -3.0), "LimitTurn caps a turn by its rate");
    using uht::re::look::EaseShare;
    Check(Near(EaseShare(0.0, true, 0.05, 0.2), 0.25) && Near(EaseShare(0.75, true, 0.05, 0.2), 1.0) && Near(EaseShare(0.9, true, 0.05, 0.2), 1.0),
          "EaseShare comes on over the time given and stops at 1");
    Check(EaseShare(1.0, false, 0.05, 0.2) == 0.0 && Near(EaseShare(0.4, true, 0.0, 0.2), 0.4),
          "EaseShare goes off at once and stands still in a frame of no time");
    using uht::re::look::ContinueTurn;
    Check(Near(ContinueTurn(-179.0, 178.0), 181.0) && Near(ContinueTurn(179.0, -178.0), -181.0),
          "ContinueTurn keeps a turn of about 180 on the side it was on");
    Check(Near(ContinueTurn(30.0, 25.0), 30.0) && Near(ContinueTurn(-20.0, 10.0), -20.0) && Near(ContinueTurn(-170.0, 540.0), 550.0),
          "ContinueTurn is the turn itself near the last one, and ends in the same place however far round the last one was");
}

// The world matrix rows the engine builds from a camera's rotation at a
// position in metres: each basis axis turned by it, then the position.
uht::re::Mat4 CameraMatrix(const uht::re::Quat& engine, const float metres[3]) {
    uht::re::Mat4 w{};
    const cameraunlock::unreal::FVector axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; ++i) {
        const cameraunlock::unreal::FVector row = cameraunlock::unreal::QuatRotateVec(engine, axes[i]);
        w.m[i][0] = static_cast<float>(row.X);
        w.m[i][1] = static_cast<float>(row.Y);
        w.m[i][2] = static_cast<float>(row.Z);
    }
    for (int i = 0; i < 3; ++i) w.m[3][i] = metres[i];
    w.m[3][3] = 1.f;
    return w;
}

void TestCameraQuat() {
    for (const uht::Rot r : {uht::Rot{0, 0, 0}, uht::Rot{20, 35, 0}, uht::Rot{-60, -150, 0}, uht::Rot{10, 179, 5}}) {
        const auto q = uht::re::CameraQuat(r);
        const uht::Rot back = uht::re::CameraRotation(q);
        Check(Near(back.pitch, r.pitch) && Near(std::remainder(back.yaw - r.yaw, 360.0), 0) && Near(back.roll, r.roll),
              "CameraRotation undoes CameraQuat");
        const float at[3] = {1.f, 2.f, 3.f};
        const auto view = uht::re::ToNeutral(CameraMatrix(q, at));
        Check(Near(view.rotation.pitch, r.pitch, 1e-3) && Near(std::remainder(view.rotation.yaw - r.yaw, 360.0), 0, 1e-3) &&
                  Near(view.rotation.roll, r.roll, 1e-3) && view.rowZeroSign == 1.f,
              "the matrix the engine builds from CameraQuat reads back as the same view");
        Check(Near(view.location.x, -300) && Near(view.location.y, 100) && Near(view.location.z, 200), "CameraMatrix keeps the position");
    }
}

// The mark in VR is drawn while the game's own reticle shows, long after the log has stopped saying so.
void TestSaidFlag() {
    uht::re::SaidFlag flag(3);
    int said = 0;
    for (int i = 0; i < 40; ++i) {
        const bool now = i % 2 == 0;
        said += flag.Set(now);
        said += flag.Set(now);
        Check(flag.On() == now, "a flag is followed after it was last said");
        Check(flag.SaidLast() == (i >= 2), "a flag says when it was said for the last time");
    }
    Check(said == 3, "a flag is said no more often than it may be");
}

}  // namespace

void RunLookTests() {
    TestSaidFlag();
    TestAngleMapRadians();
    TestAngleMapWraps();
    TestAngleMapFails();
    TestAngleMapDropsOneOutlier();
    TestMouseScale();
    TestMouseScaleSkipsBackAndForth();
    TestWrapAndLimit();
    TestCameraQuat();
}
