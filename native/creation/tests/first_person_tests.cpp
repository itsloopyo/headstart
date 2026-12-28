// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// creation_first_person.cpp's detour, installed on a render setup of the
// test's own, over cameras laid out as Fallout 4 lays them out. The frame
// history behind view::MatchOf is the backend's own class.

#include <cmath>
#include <cstring>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>

#include "aim_hold.h"
#include "check.h"
#include "creation_eyes.h"
#include "creation_first_person.h"
#include "creation_view.h"
#include "node_math.h"
#include "ship_math.h"

using namespace uht;
using namespace uht::creation;

namespace {

constexpr std::size_t kWorldAt = 0x70, kFrustumAt = 0x160;
constexpr Orientation kO = Orientation::AxesInRows;
constexpr double kRight = 0.8, kTop = 0.45;

struct FakeCamera {
    alignas(16) std::uint8_t bytes[0x200] = {};
    void Frustum(double left, double right, double top, double bottom) {
        const float f[4] = {static_cast<float>(left), static_cast<float>(right), static_cast<float>(top), static_cast<float>(bottom)};
        std::memcpy(bytes + kFrustumAt, f, sizeof(f));
    }
    void Scaled(double ratio) { Frustum(-kRight * ratio, kRight * ratio, kTop * ratio, -kTop * ratio); }
    void Put(const Transform& t) {
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) {
                const float v = static_cast<float>(t.rot[r][c]);
                std::memcpy(bytes + kWorldAt + r * RowStride(Storage::Padded) + c * 4, &v, 4);
            }
        const float tail[4] = {static_cast<float>(t.t[0]), static_cast<float>(t.t[1]), static_cast<float>(t.t[2]), 1.0f};
        std::memcpy(bytes + kWorldAt + TranslateAt(Storage::Padded), tail, sizeof(tail));
    }
};

FakeCamera g_world, g_pass;
FakeCamera* g_worldGlobal = &g_world;
FakeCamera* g_passGlobal = &g_pass;
std::uint8_t g_same = 0;

ship::FramePairs<32> g_pairs;
int g_writes = 0;
bool g_throughLens = false;
Transform g_written{};

Transform Facing(double pitch, double yaw, double roll) {
    Transform t{};
    FromShared({100, 200, 300}, {pitch, yaw, roll}, kO, 70.0, t);
    return t;
}

const Transform g_clean = Facing(-5, 40, 0), g_view = Facing(5, 65, 4);

volatile int g_setups = 0;
__declspec(noinline) void Setup() {
    for (int i = 0; i < 3; ++i) g_setups = g_setups + i;
}
// Called through a pointer the compiler cannot see through, so the detour is.
void (*volatile g_callSetup)() = &Setup;

void Frames(int n) {
    for (int i = 0; i < n; ++i) g_callSetup();
}

// A frame drawn with `ratio` between the arms' frustum and the world's.
void Scene(double ratio, const Transform& held) {
    g_same = 0;
    g_world.Scaled(1);
    g_pass.Scaled(ratio);
    g_pass.Put(held);
    g_pairs.Clear();
    g_pairs.Add({g_view, g_clean});
    g_writes = 0;
}

// Where a camera facing `rot` draws the direction `d`, across and up the screen.
void Ndc(const double rot[3][3], double ratio, const double d[3], double out[2]) {
    double a[3][3], v[3];
    for (int i = 0; i < 3; ++i) {
        Axis(rot, kO, i, a[i]);
        v[i] = a[i][0] * d[0] + a[i][1] * d[1] + a[i][2] * d[2];
    }
    out[0] = v[2] / v[0] / (kRight * ratio);
    out[1] = v[1] / v[0] / (kTop * ratio);
}

bool AimLandsOnTheWorlds(const Transform& clean, const Transform& view, double ratio) {
    double aim[3], world[2], pass[2];
    Axis(clean.rot, kO, 0, aim);
    Ndc(view.rot, 1, aim, world);
    Ndc(g_written.rot, ratio, aim, pass);
    return std::hypot(world[0] - pass[0], world[1] - pass[1]) < 1e-5;
}

void TurnsWiderAndNarrower() {
    for (const double ratio : {1.3, 0.6}) {
        Scene(ratio, g_view);
        Frames(1);
        CHECK(g_writes == 1);
        CHECK(AimLandsOnTheWorlds(g_clean, g_view, ratio));
    }
}

void TurnsByTheFrameThePassHolds() {
    Scene(1.3, g_view);
    g_pairs.Add({Facing(-10, 10, 0), Facing(0, 35, 0)});
    Frames(1);
    CHECK(g_writes == 1);
    CHECK(AimLandsOnTheWorlds(g_clean, g_view, 1.3));
}

void LeavesWhatNeedsNoTurn() {
    Scene(1.3, g_clean);
    Frames(1);
    CHECK(g_writes == 0);
    Scene(1, g_view);
    Frames(1);
    CHECK(g_writes == 0);
    Scene(1.3, g_view);
    g_same = 1;
    Frames(1);
    CHECK(g_writes == 0);
    Scene(1.3, g_view);
    g_pairs.Clear();
    Frames(1);
    CHECK(g_writes == 0);
    Scene(1.3, Facing(20, -80, 0));
    Frames(1);
    CHECK(g_writes == 0);
    Scene(1.3, g_view);
    g_pass.Frustum(-1, 1.2, kTop, -kTop);
    Frames(1);
    CHECK(g_writes == 0);
}

bool Says(const char* why) { return hold::NotInPlace().find(why) != std::string::npos; }

void ReportsWhatTheSetupsShow() {
    hold::ResetForTest();
    // Ends the run of verdicts the tests before this left.
    Scene(1.3, g_view);
    g_pass.Frustum(-1, 1.2, kTop, -kTop);
    Frames(1);
    hold::Require("weapon-view");

    Scene(1.3, Facing(20, -80, 0));
    Frames(60);
    CHECK(Says("not installed yet"));
    Frames(60);
    CHECK(Says("holds no recent frame's view"));

    Scene(1.3, g_view);
    Frames(120);
    CHECK(hold::NotInPlace().empty());

    // With no head pose drawn there is nothing to turn, which is no failure.
    g_pairs.Clear();
    Frames(300);
    CHECK(hold::NotInPlace().empty());

    // Good and bad frames taking turns change nothing.
    for (int i = 0; i < 300; ++i) {
        Scene(1.3, i % 2 ? g_view : Facing(20, -80, 0));
        Frames(1);
    }
    CHECK(hold::NotInPlace().empty());

    Scene(1.3, g_view);
    g_pass.Frustum(-1, 1.2, kTop, -kTop);
    Frames(120);
    CHECK(Says("off centre"));

    Scene(1, g_view);
    Frames(120);
    CHECK(hold::NotInPlace().empty());

    // A headset's lens is off centre, and the arms and the world are both drawn by it.
    g_throughLens = true;
    Scene(1.3, g_view);
    g_world.Frustum(-1, 1.2, kTop, -kTop), g_pass.Frustum(-1, 1.2, kTop, -kTop);
    Frames(300);
    CHECK(g_writes == 0 && hold::NotInPlace().empty());
    g_throughLens = false;
}

}  // namespace

bool uht::creation::eyes::ThroughLens() { return g_throughLens; }

namespace uht::creation::view {

ship::Match MatchOf(const double rot[3][3]) { return g_pairs.Nearest(rot); }

bool WriteTransform(std::uintptr_t at, const Transform& t, Storage s) {
    CHECK(at == reinterpret_cast<std::uintptr_t>(&g_pass) + kWorldAt);
    CHECK(s == Storage::Padded);
    ++g_writes;
    g_written = t;
    return true;
}

}  // namespace uht::creation::view

int main() {
    test::Run("install", [] {
        cameraunlock::hooks::InitializeHooksOrThrow();
        Layout layout;
        layout.storage = Storage::Padded;
        layout.world = kWorldAt;
        layout.frustum = kFrustumAt;
        layout.frustumRight = kFrustumAt + 4;
        layout.frustumTop = kFrustumAt + 8;
        first_person::Install(layout, kO,
                              {reinterpret_cast<std::uintptr_t>(&Setup), reinterpret_cast<std::uintptr_t>(&g_worldGlobal),
                               reinterpret_cast<std::uintptr_t>(&g_passGlobal), reinterpret_cast<std::uintptr_t>(&g_same)});
    });
    test::Run("turns wider and narrower", TurnsWiderAndNarrower);
    test::Run("turns by the frame the pass holds", TurnsByTheFrameThePassHolds);
    test::Run("leaves what needs no turn", LeavesWhatNeedsNoTurn);
    test::Run("reports what the setups show", ReportsWhatTheSetupsShow);
    return test::Tally();
}
