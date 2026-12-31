// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The view hook's arithmetic that reads nothing from the engine: what
// MinimalViewInfo.FOV measures, the turn to the side, the first-person
// camera's flight a frame at a time, and which local player a view is for, and what 3D
// decides by itself.

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <unordered_set>
#include <vector>

#include "aim_point.h"
#include "check.h"
#include "body_copy_flag.h"
#include "body_copy_map.h"
#include "body_copy_tries.h"
#include "com_object.h"
#include "eye_by_eye.h"
#include "particle_lights.h"
#include "decal_pass.h"
#include "first_person_hide.h"
#include "first_person_hold.h"
#include "vr/headset.h"
#include "headset_math.h"
#include "level_hold.h"
#include "stereo_detour.h"
#include "stereo_rules.h"
#include "view_flight.h"
#include "view_fov.h"
#include "abzu_swim.h"
#include "seen_volume.h"
#include "stand_in.h"
#include "steering_view.h"
#include "view_scene.h"
#include "wall_hold.h"
#include "weapon_view_fov.h"

#include <cameraunlock/memory/process_memory.h>

using namespace uht;
using namespace uht::view;
using cameraunlock::camera::FovAxis;
using uht::test::Near;

namespace {

void TestMeasuredFov() {
    const auto is = [](const std::optional<FovMeasure>& m, FovAxis axis, double aspect) {
        return m && m->axis == axis && Near(m->aspect, aspect);
    };
    const float none = 0.0f;
    const double wide = 1920.0 / 1080.0;

    CHECK(!MeasuredFov(4, false, none, 1920, 1080, false));
    for (const FovMeasure& m : {FovMeasure{FovAxis::Vertical, 1, 16.0 / 9}, FovMeasure{FovAxis::Horizontal, 16.0 / 9, 1}})
        CHECK(std::fabs(HorizontalTan(DegAcross(0.4, m), m) - 0.4) < 1e-9);
    CHECK(!MeasuredFov(255, true, 2.35f, 1920, 1080, true));

    // A constrained view is horizontal at its own aspect ratio, whatever the player's constraint.
    CHECK(is(MeasuredFov(kMaintainYFov, true, 2.35f, 1920, 1080, false), FovAxis::Horizontal, 2.35f));
    CHECK(is(MeasuredFov(kMaintainXFov, true, 1.25f, 1920, 1080, true), FovAxis::Horizontal, 1.25f));
    CHECK(!MeasuredFov(kMaintainXFov, true, none, 1920, 1080, false));
    CHECK(!MeasuredFov(kMaintainXFov, true, -1.0f, 1920, 1080, false));
    CHECK(!MeasuredFov(kMaintainXFov, true, std::numeric_limits<float>::quiet_NaN(), 1920, 1080, false));
    CHECK(!MeasuredFov(kMaintainXFov, true, std::numeric_limits<float>::infinity(), 1920, 1080, false));

    CHECK(is(MeasuredFov(kMaintainXFov, false, none, 1920, 1080, false), FovAxis::Horizontal, wide));
    CHECK(is(MeasuredFov(kMaintainXFov, false, 1.5f, 1080, 1920, true), FovAxis::Horizontal, 1080.0 / 1920.0));

    CHECK(is(MeasuredFov(kMajorAxisFov, false, none, 1920, 1080, false), FovAxis::Horizontal, wide));
    CHECK(is(MeasuredFov(kMajorAxisFov, false, none, 1080, 1920, false), FovAxis::Vertical, 1.0));
    CHECK(is(MeasuredFov(kMajorAxisFov, false, none, 1000, 1000, false), FovAxis::Vertical, 1.0));
    CHECK(is(MeasuredFov(kMajorAxisFov, false, 1.5f, 1080, 1920, true), FovAxis::Horizontal, 1.5));

    // BestAxisFOV (The Ascent): horizontal across a picture no wider than the view's own ratio,
    // horizontal at that ratio on a wider one, switch or no switch.
    const float own = 16.0f / 9.0f;
    for (const bool atViewAspect : {false, true}) {
        CHECK(is(MeasuredFov(kBestAxisFov, false, own, 1280, 1440, atViewAspect), FovAxis::Horizontal, 1280.0 / 1440.0));
        CHECK(is(MeasuredFov(kBestAxisFov, false, own, 3440, 1440, atViewAspect), FovAxis::Horizontal, own));
        CHECK(is(MeasuredFov(kBestAxisFov, false, own, 5120, 1440, atViewAspect), FovAxis::Horizontal, own));
        CHECK(is(MeasuredFov(kBestAxisFov, false, none, 5120, 1440, atViewAspect), FovAxis::Vertical, 1.0));
        CHECK(is(MeasuredFov(kBestAxisFov, true, own, 5120, 1440, atViewAspect), FovAxis::Horizontal, own));
    }

    // MaintainYFOV: vertical on a build without the switch whatever the view's aspect ratio,
    // horizontal at it on one with it where the ratio is set.
    CHECK(is(MeasuredFov(kMaintainYFov, false, none, 1920, 1080, false), FovAxis::Vertical, 1.0));
    CHECK(is(MeasuredFov(kMaintainYFov, false, 1.5f, 1920, 1080, false), FovAxis::Vertical, 1.0));
    CHECK(is(MeasuredFov(kMaintainYFov, false, 1.5f, 1920, 1080, true), FovAxis::Horizontal, 1.5));
    CHECK(is(MeasuredFov(kMaintainYFov, false, none, 1920, 1080, true), FovAxis::Vertical, 1.0));
    CHECK(is(MeasuredFov(kMaintainYFov, false, std::numeric_limits<float>::infinity(), 1920, 1080, true), FovAxis::Vertical, 1.0));
}

void TestViewShapeLine() {
    const std::string fullscreen16x9 = ViewShapeLine(kMaintainYFov, false, 0.0f, 1920, 1080, 5120, 1440);
    CHECK(fullscreen16x9 ==
          "the game window is 1920x1080 (1.78:1) on a 5120x1440 screen (3.56:1); the local player keeps the vertical FOV "
          "(MaintainYFOV), so a wider window shows more at the sides; the view holds no aspect ratio of its own");
    const std::string barred = ViewShapeLine(kMaintainXFov, true, 1.7777f, 5120, 1440, 0, 0);
    CHECK(barred ==
          "the game window is 5120x1440 (3.56:1); the local player keeps the horizontal FOV (MaintainXFOV), so a wider "
          "window shows less above and below; the view holds its own aspect ratio, 1.78:1, and the engine bars the window to it");
    CHECK(ViewShapeLine(kMajorAxisFov, false, 0.0f, 100, 100, 100, 100).find("(MajorAxisFOV)") != std::string::npos);
    CHECK(ViewShapeLine(kBestAxisFov, false, 0.0f, 100, 100, 100, 100).find("(BestAxisFOV)") != std::string::npos);
    CHECK(ViewShapeLine(255, false, 0.0f, 100, 100, 100, 100).find("not one this backend knows") != std::string::npos);
    CHECK(ViewShapeLine(kMaintainYFov, false, 0.0f, 0, 0, 0, 0).find("0x0 (0.00:1);") != std::string::npos);
    CHECK(ViewShapeLine(kMaintainYFov, true, std::numeric_limits<float>::quiet_NaN(), 100, 100, 0, 0)
              .find("its AspectRatio does not read as one") != std::string::npos);
    CHECK(ViewShapeLine(kMaintainYFov, true, 0.0f, 100, 100, 0, 0).find("does not read as one") != std::string::npos);
}

void TestHorizontalTan() {
    const auto tanAt = [](double deg, std::uint8_t constraint, bool constrained, float viewAspect, long w, long h, bool atViewAspect) {
        return HorizontalTan(deg, MeasuredFov(constraint, constrained, viewAspect, w, h, atViewAspect));
    };
    const auto half = [](double deg) { return std::tan(deg / 2 * 3.14159265358979323846 / 180.0); };
    CHECK(Near(tanAt(90.0, kMaintainXFov, false, 0, 1920, 1080, false), 1.0));
    CHECK(Near(tanAt(90.0, kMajorAxisFov, false, 0, 5120, 1440, false), 1.0));
    CHECK(Near(tanAt(60.0, kMaintainYFov, false, 0, 1920, 1080, false), half(60.0) * 1920.0 / 1080.0));
    CHECK(tanAt(60.0, kMaintainYFov, false, 0, 0, 0, false) == 0.0);
    CHECK(tanAt(60.0, kMaintainYFov, false, 0, 1920, 0, false) == 0.0);
    CHECK(HorizontalTan(60.0, std::nullopt) == 0.0);

    // A view barred to its own shape is no wider on a wider window.
    CHECK(Near(tanAt(85.0, kMaintainYFov, true, 2.0f, 5120, 1440, true), half(85.0)));
    // Horizontal at the view's own shape (Ghostrunner 2): the FOV itself on a window of that
    // shape, wider on a wider one.
    CHECK(Near(tanAt(85.0, kMaintainYFov, false, 2.0f, 2000, 1000, true), half(85.0)));
    CHECK(Near(tanAt(85.0, kMaintainYFov, false, 2.0f, 4000, 1000, true), 2 * half(85.0)));
    CHECK(Near(AcrossDeg(90.0, MeasuredFov(kMaintainYFov, false, 2.0f, 2000, 1000, true)), 90.0));
    CHECK(Near(half(AcrossDeg(90.0, MeasuredFov(kMaintainYFov, false, 2.0f, 4000, 1000, true))), 2.0));
    CHECK(Near(tanAt(85.0, kMaintainYFov, false, 2.0f, 1000, 1000, true), half(85.0) / 2));
}

// The Ascent's first person is 59 degrees up and down at every screen shape, and a mark `turn`
// degrees off the view's middle lands where the engine's own matrix draws it: x by
// aspect-at-16:9 over window aspect, y by the ratio alone (CalculateProjectionMatrixGivenView,
// RVA 0x2a639c0). Read as horizontal across the window, as it was, the crosshair at 32:9 went
// twice as far as the picture.
void TestBestAxisCrosshair() {
    constexpr double kVertical = 59.0, kTurn = 10.0;
    constexpr double kRad = 3.14159265358979323846 / 180.0;
    const float own = 16.0f / 9.0f;
    const double up = std::tan(kVertical / 2 * kRad);
    for (const auto& [w, h] : {std::pair{1920L, 1080L}, {3440L, 1440L}, {5120L, 1440L}, {2560L, 1440L}, {1280L, 1440L}}) {
        const auto measure = MeasuredFov(kBestAxisFov, false, own, w, h, false);
        CHECK(measure.has_value());
        const double aspect = static_cast<double>(w) / h;
        const double fov = cameraunlock::camera::fov::FromVertical(kVertical, measure->axis, measure->aspect);
        CHECK(Near(HorizontalTan(fov, measure), up * aspect));
        // The matrix: below the view's own ratio X is 1 / tan(FOV / 2), above it the FOV is made
        // vertical at that ratio and X is that by height over width.
        const double tanFov = std::tan(fov / 2 * kRad);
        const double engineX = aspect <= own ? 1 / tanFov : own / tanFov / aspect;
        double x = 0, y = 0;
        const cameraunlock::unreal::FVector ahead{1000, 0, 0};
        CHECK(uht::steering::Project(ahead, {0, 0, 0}, {0, kTurn, 0}, AcrossDeg(fov, measure), FovAxis::Horizontal,
                                     static_cast<double>(w), static_cast<double>(h), x, y));
        CHECK(Near(x, -std::tan(kTurn * kRad) * engineX));
        CHECK(Near(y, 0.0));
    }
}

void TestWeaponFovOverwrite() {
    weapon::Overwrite o;
    CHECK(!o.Written());
    CHECK(o.Give(85.5f, 110.0f) == 110.0f);
    CHECK(o.Written());
    CHECK(!o.Give(110.0f, 110.0f));
    CHECK(o.Give(110.0f, 100.0f) == 100.0f);
    CHECK(o.Back(100.0f) == 85.5f);
    CHECK(!o.Written());

    // The game sets its own again, at another window shape: that is what goes back.
    CHECK(o.Give(85.5f, 110.0f) == 110.0f);
    CHECK(o.Give(101.0f, 110.0f) == 110.0f);
    CHECK(o.Back(110.0f) == 101.0f);

    // The game has set its own since the last write: nothing to put back.
    CHECK(o.Give(85.5f, 110.0f) == 110.0f);
    CHECK(!o.Back(85.5f));

    // The view's FOV is the game's value: nothing to write either way.
    CHECK(!o.Give(85.5f, 85.5f));
    CHECK(!o.Back(85.5f));
}

void TestTurnedToSide() {
    namespace cu = ::cameraunlock::unreal;
    const cu::FRotator level{0, 0, 0};
    CHECK(Near(TurnedToSideDeg(level, level), 0.0));
    CHECK(Near(TurnedToSideDeg(level, {0, 30, 0}), 30.0));
    CHECK(Near(TurnedToSideDeg(level, {0, -30, 0}), 30.0));
    CHECK(Near(TurnedToSideDeg({0, 90, 0}, {0, 120, 0}), 30.0));
    CHECK(Near(TurnedToSideDeg({0, 170, 0}, {0, -170, 0}), 20.0));
    CHECK(Near(TurnedToSideDeg(level, {0, 150, 0}), 150.0));
    // Looking up or down turns nothing to the side, and takes nothing off a turn that is.
    CHECK(Near(TurnedToSideDeg(level, {40, 0, 0}), 0.0));
    CHECK(Near(TurnedToSideDeg(level, {-40, 20, 0}), 20.0));
    // The side is the clean view's own: a clean view that looks down counts a yaw as less.
    CHECK(Near(TurnedToSideDeg({-60, 0, 0}, {-60, 0, 0}), 0.0));
    CHECK(TurnedToSideDeg({-60, 0, 0}, {-60, 30, 0}) < 30.0);
    // Roll about the forward axis moves it nowhere.
    CHECK(Near(TurnedToSideDeg(level, {0, 0, 45}), 0.0));
}

void TestFlight() {
    namespace cu = ::cameraunlock::unreal;
    using Way = Flight::Way;
    const double gameFov = 90.0;
    const DrawnEye eye{{100, 200, 300}, {0, 45, 0}, 0.0f};
    const DrawnEye eyeOwnFov{{100, 200, 300}, {0, 45, 0}, 75.0f};
    const std::optional<std::pair<cu::FVector, cu::FRotator>> noEye;
    // A frame of 16 ms moves the flight 0.016 / kFlightSeconds; a long one no more than kFlightMostAFrame.
    const double frame = 0.016 / first_person::kFlightSeconds;
    const double most = first_person::kFlightMostAFrame / first_person::kFlightSeconds;

    {
        // Switched off and never drawn: no flight, the camera stays the game's.
        Flight f;
        CHECK(StepFlight(f, 1000.0, nullptr, gameFov, true, false, false, noEye) == Way::None);
        CHECK(f.way == Way::None && f.at == 0.0 && f.ms == 1000.0);
    }
    {
        // Drawn with first person already on (a gate let go): cut straight to the eye.
        Flight f;
        CHECK(StepFlight(f, 1000.0, &eye, gameFov, false, false, false, noEye) == Way::None);
        CHECK(f.way == Way::None && f.at == 1.0 && f.ms == 1000.0);
        CHECK(f.eye.location.X == 100 && f.eye.rotation.Yaw == 45);
        // An eye with no FOV of its own is flown to at the game's.
        CHECK(f.eye.fov == gameFov && !f.eyeOwnFov);
    }
    {
        // Held by a gate (not switched off): cut straight back to the game's camera.
        Flight f;
        StepFlight(f, 1000.0, &eye, gameFov, false, false, false, noEye);
        CHECK(StepFlight(f, 1016.0, nullptr, gameFov, false, false, true, noEye) == Way::None);
        CHECK(f.way == Way::None && f.at == 0.0);
        // The eye it last drew is kept.
        CHECK(f.eye.location.X == 100);
    }
    {
        // Switched on: flies in from the game's camera, a frame's step at a time, and lands.
        Flight f;
        StepFlight(f, 1000.0, nullptr, gameFov, true, false, false, noEye);
        CHECK(StepFlight(f, 1016.0, &eyeOwnFov, gameFov, false, true, false, noEye) == Way::In);
        CHECK(f.way == Way::In && Near(f.at, frame));
        CHECK(f.eye.fov == 75.0 && f.eyeOwnFov);
        CHECK(StepFlight(f, 1032.0, &eyeOwnFov, gameFov, false, false, false, noEye) == Way::None);
        CHECK(f.way == Way::In && Near(f.at, 2 * frame));
        // A frame that took a second moves it no further than the cap.
        CHECK(StepFlight(f, 2032.0, &eyeOwnFov, gameFov, false, false, false, noEye) == Way::None);
        CHECK(f.way == Way::In && Near(f.at, 2 * frame + most));
        for (int i = 0; i < 20 && f.way == Way::In; ++i)
            StepFlight(f, 3000.0 + 1000.0 * i, &eyeOwnFov, gameFov, false, false, false, noEye);
        CHECK(f.way == Way::None && f.at == 1.0);
    }
    {
        // Switched off while drawn: flies out, from where the eye is now, and lands on the game's camera.
        Flight f;
        StepFlight(f, 1000.0, &eye, gameFov, false, false, false, noEye);
        const std::optional<std::pair<cu::FVector, cu::FRotator>> moved{{{500, 600, 700}, {0, 90, 0}}};
        CHECK(StepFlight(f, 1016.0, nullptr, gameFov, true, false, true, moved) == Way::Out);
        CHECK(f.way == Way::Out && Near(f.at, 1.0 - frame));
        CHECK(f.eye.location.X == 500 && f.eye.rotation.Yaw == 90);
        // The eye's FOV is the one it was last drawn at.
        CHECK(f.eye.fov == gameFov);
        // Without the eye this frame (the mesh is gone) it leaves from where it last was.
        CHECK(StepFlight(f, 1032.0, nullptr, gameFov, true, true, false, noEye) == Way::None);
        CHECK(f.way == Way::Out && Near(f.at, 1.0 - 2 * frame) && f.eye.location.X == 500);
        for (int i = 0; i < 20 && f.way == Way::Out; ++i)
            StepFlight(f, 3000.0 + 1000.0 * i, nullptr, gameFov, true, true, false, noEye);
        CHECK(f.way == Way::None && f.at == 0.0);
    }
    {
        // Switched off part of the way in: turns round from where it is.
        Flight f;
        StepFlight(f, 1000.0, nullptr, gameFov, true, false, false, noEye);
        StepFlight(f, 1016.0, &eye, gameFov, false, true, false, noEye);
        StepFlight(f, 1032.0, &eye, gameFov, false, false, false, noEye);
        CHECK(StepFlight(f, 1048.0, nullptr, gameFov, true, false, false, noEye) == Way::Out);
        CHECK(f.way == Way::Out && Near(f.at, frame));
        // Switched on again on the way out: flies in again from there.
        CHECK(StepFlight(f, 1064.0, &eye, gameFov, false, true, false, noEye) == Way::In);
        CHECK(f.way == Way::In && Near(f.at, 2 * frame));
    }
    {
        // A gate that closes during a flight in ends it: the next frame is the game's camera.
        Flight f;
        StepFlight(f, 1000.0, nullptr, gameFov, true, false, false, noEye);
        StepFlight(f, 1016.0, &eye, gameFov, false, true, false, noEye);
        CHECK(StepFlight(f, 1032.0, nullptr, gameFov, false, false, false, noEye) == Way::None);
        CHECK(f.way == Way::None && f.at == 0.0);
    }
}

void TestPlayerAmong() {
    const std::uintptr_t players[] = {0x1000, 0x2000, 0x3000, 0x4000, 0x5000};
    CHECK(PlayerAmong(0x1000, players, 5, 4) == 0);
    CHECK(PlayerAmong(0x4000, players, 5, 4) == 3);
    // A local player the game instance does not list is no tracker's player, not player one.
    CHECK(PlayerAmong(0x9000, players, 5, 4) == -1);
    CHECK(PlayerAmong(0x5000, players, 5, 4) == -1);
    CHECK(PlayerAmong(0x2000, players, 1, 4) == -1);
    CHECK(PlayerAmong(0x1000, nullptr, 0, 4) == -1);
}

void TestHideByPlayers() {
    using first_person::HideBy;
    // One local player, or a count that does not read: hides on the body reach no one else.
    CHECK(first_person::AloneOnScreen(0));
    CHECK(first_person::AloneOnScreen(1));
    // Couch co-op: the other player's view draws this body, so the head bone stays.
    CHECK(!first_person::AloneOnScreen(2));
    CHECK(!first_person::AloneOnScreen(4));
    // The player's own list hides a component from that view alone, at any count.
    CHECK(first_person::HideComponent(true, 1) == HideBy::OwnView);
    CHECK(first_person::HideComponent(true, 2) == HideBy::OwnView);
    // Without it, every view loses the component only while no one else is drawn.
    CHECK(first_person::HideComponent(false, 1) == HideBy::EveryView);
    CHECK(first_person::HideComponent(false, 0) == HideBy::EveryView);
    CHECK(first_person::HideComponent(false, 2) == HideBy::Nothing);
    // The head bone: hidden on the body for one player, left shown in couch co-op once the
    // player's own list holds a part of the head, and hidden as before where it holds none
    // (a profile with no hide_components, or a list that took nothing).
    CHECK(first_person::HideBoneOnBody(1, false, false));
    CHECK(first_person::HideBoneOnBody(1, true, false));
    CHECK(first_person::HideBoneOnBody(0, true, false));
    CHECK(!first_person::HideBoneOnBody(2, true, false));
    CHECK(first_person::HideBoneOnBody(2, false, false));
    // The player sees a copy of the body without its head: the body keeps it, alone or not, for its shadow.
    CHECK(!first_person::HideBoneOnBody(0, false, true));
    CHECK(!first_person::HideBoneOnBody(1, false, true));
    CHECK(!first_person::HideBoneOnBody(2, false, true));
}

// Memory over this test's own buffers.
struct OwnMemory : cameraunlock::memory::Memory {
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        std::memcpy(out, reinterpret_cast<const void*>(addr), size);
        return true;
    }
};

// The right eye's decals leave the left one's: the engine takes it for the second of a stereo pair when it asks, and never else.
void TestDecals() {
    std::printf("-- decals of both eyes\n");
    using Code = std::vector<std::uint8_t>;
    // cmp dword [rsi+0AF0h], 1 | ja | nop ... | xor r9d, r9d | mov rdx, rsi | mov rcx, rdi | call
    constexpr std::size_t kCompare = 0x20, kCall = 0x90;
    Code site(kCall + 5, 0x90);
    const auto put = [](Code& code, std::size_t at, const Code& bytes) { std::copy(bytes.begin(), bytes.end(), code.begin() + at); };
    put(site, kCompare, {0x83, 0xbe, 0xf0, 0x0a, 0, 0, 1, 0x77, 0x5b});
    put(site, kCall - 9, {0x45, 0x33, 0xc9, 0x48, 0x8b, 0xd6, 0x48, 0x8b, 0xcf, 0xe8});
    CHECK(eyes::StereoPassAskedBefore(site, kCall) == 0xaf0u);
    const auto with = [&](std::size_t at, const Code& bytes) {
        Code code = site;
        put(code, at, bytes);
        return eyes::StereoPassAskedBefore(code, kCall);
    };
    // Another view's, another number, no jump past it, another stage, the question twice, and no call.
    CHECK(!with(kCompare + 1, {0xbf}) && !with(kCompare + 6, {2}) && !with(kCompare + 7, {0x90}) && !with(kCall - 9, {0x90}));
    CHECK(!with(kCompare + 0x20, {0x83, 0xbe, 0xf4, 0x0a, 0, 0, 1, 0x77, 0x5b}) && !with(kCall, {0xe9}));
    // The view in r14, and the far jump.
    Code extended = site;
    put(extended, kCompare - 1, {0x41, 0x83, 0xbe, 0xf0, 0x0a, 0, 0, 1, 0x0f, 0x87, 0x5b, 0, 0, 0});
    CHECK(!eyes::StereoPassAskedBefore(extended, kCall));
    put(extended, kCall - 6, {0x49});
    CHECK(eyes::StereoPassAskedBefore(extended, kCall) == 0xaf0u);

    // A module with that call: its function counts only where it names the texture.
    struct Functions final : cameraunlock::memory::CodeMap {
        std::uintptr_t base = 0;
        cameraunlock::memory::Range PartAt(std::uintptr_t) const override { return {}; }
        std::uintptr_t RootOf(std::uintptr_t at) const override { return base + (at - base) / 0x200 * 0x200; }
        std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override { return {{root, root + 0x200}}; }
    };
    Code image(0x800, 0xcc);
    Functions functions;
    functions.base = reinterpret_cast<std::uintptr_t>(image.data());
    cameraunlock::memory::ModuleMap module;
    module.base = functions.base, module.end = module.base + image.size();
    module.code = {{module.base, module.base + 0x600}}, module.readonly = {{module.base + 0x600, module.end}};
    const auto passes = [&] { return eyes::DecalPasses(OwnMemory{}, functions, module); };
    put(image, 0x200, site);
    const auto rel = [&](std::size_t at, std::int32_t v) { std::memcpy(image.data() + at, &v, sizeof v); };
    rel(0x200 + kCall + 1, 0x400 - static_cast<int>(0x200 + kCall + 5));
    const char name[] = "\0\0D\0B\0u\0f\0f\0e\0r\0A\0\0";
    std::memcpy(image.data() + 0x640, name, sizeof name);
    CHECK(passes().empty());
    put(image, 0x480, {0x4c, 0x8d, 0x05});
    rel(0x483, 0x642 - 0x487);
    CHECK((passes() == std::set<eyes::DecalPass>{{functions.base + 0x400, 0xaf0}}));

    // The engine: each view that is not the second of a pair clears what is gathered, and the world is drawn at the end.
    struct View {
        std::uintptr_t family = 0;
        std::int32_t pass = 0;
        std::int32_t during = -1, asked = -1;
    };
    constexpr std::size_t kPass = offsetof(View, pass);
    std::array<View, 3> views{};
    std::array<std::uintptr_t, 3> pointers{};
    eyes::FrameViewList family{pointers.data(), 2, 3};
    for (std::size_t i = 0; i < views.size(); ++i) {
        views[i].family = reinterpret_cast<std::uintptr_t>(&family);
        pointers[i] = reinterpret_cast<std::uintptr_t>(&views[i]);
    }
    eyes::SecondOfTwo second;
    std::vector<int> gathered;
    int beside = 0;
    const auto frame = [&](int stage) {
        gathered.clear(), beside = 0;
        for (int i = 0; i < family.num; ++i) {
            if ((views[i].asked = views[i].pass) <= 1) gathered.clear();
            beside += second.Around(pointers[i], stage, kPass, [&] { gathered.push_back(i), views[i].during = views[i].pass; });
        }
    };
    for (int again = 0; again < 2; ++again) {
        frame(0);
        CHECK((gathered == std::vector{0, 1}) && beside == 1);
        CHECK(views[0].during == 0 && views[1].during == 0 && views[0].pass == 0 && views[1].pass == 0);
    }
    // A later stage, one view and three are the engine's own.
    frame(1);
    CHECK((gathered == std::vector{1}) && !beside);
    // A frame that ended after its left eye, and the next one with the same views.
    second.Around(pointers[0], 0, kPass, [] {});
    CHECK(views[1].pass == 2);
    frame(0);
    CHECK((gathered == std::vector{0, 1}) && !views[0].pass && !views[1].pass);
    for (const std::int32_t other : {1, 3}) {
        family.num = other, views[1].asked = 0;
        frame(0);
        CHECK(gathered == std::vector{other - 1} && !beside && !views[1].pass && !views[1].asked);
    }
    // A pair of the game's own is left as it is.
    family.num = 2, views[0].pass = 1, views[1].pass = 2;
    frame(0);
    CHECK((gathered == std::vector{0, 1}) && views[0].pass == 1 && views[1].pass == 2 && views[1].during == 2 && !beside);
}

// Particle lights that a frame of two eyes leaves without a word whose places are whose are gathered again for one of them.
void TestParticleLights() {
    std::printf("-- particle lights\n");
    using Code = std::vector<std::uint8_t>;
    // mov rax, [rdi] | lea r8, [rsi+10h] | lea rdx, [r14+10h] | mov rcx, [rax+10h] | mov rax, [rcx] | call [rax+80h] | lea rdi, [rdi+8]
    const Code loop{0x48, 0x8b, 0x07, 0x4c, 0x8d, 0x46, 0x10, 0x49, 0x8d, 0x56, 0x10, 0x48, 0x8b, 0x48, 0x10,
                    0x48, 0x8b, 0x01, 0xff, 0x90, 0x80, 0, 0, 0, 0x48, 0x8d, 0x7f, 0x08};
    const auto is = [](Code code, std::size_t at) {
        code.resize(code.size() + 16, 0xcc);
        return eyes::GathersLights(code, at);
    };
    const auto with = [&](std::size_t at, std::uint8_t byte) {
        Code code = loop;
        code[at] = byte;
        return code;
    };
    CHECK(is(loop, 15) == 0x10u);
    // mov rax, [r12] | mov rdx, r15 | lea r8, [r12+10h] | mov rcx, [rax+8] | mov rax, [rcx] | call [rax+78h] | add r12, 8
    CHECK(is({0x49, 0x8b, 0x04, 0x24, 0x49, 0x8b, 0xd7, 0x4d, 0x8d, 0x44, 0x24, 0x10, 0x48, 0x8b, 0x48, 0x08,
              0x48, 0x8b, 0x01, 0xff, 0x50, 0x78, 0x49, 0x83, 0xc4, 0x08}, 16) == 0x10u);
    // Another register stepped, a step of 16, the object from another place than the item, no list, and a call on the item itself.
    CHECK(!is(with(26, 0x76), 15) && !is(with(27, 0x10), 15) && !is(with(13, 0x4b), 15) && !is(with(3, 0x48), 15) && !is(with(14, 0), 15));
    // The list on the stack: lea r8, [rbp+10h].
    CHECK(!is(with(5, 0x45), 15));

    // The search over a module: nothing, one, and one more in another function, each with where its list is.
    struct Functions final : cameraunlock::memory::CodeMap {
        std::uintptr_t first, second;
        cameraunlock::memory::Range PartAt(std::uintptr_t) const override { return {}; }
        std::uintptr_t RootOf(std::uintptr_t at) const override { return at >= second ? second : first; }
        std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t) const override { return {}; }
    };
    std::vector<std::uint8_t> code(0x400, 0xcc);
    Functions functions;
    functions.first = reinterpret_cast<std::uintptr_t>(code.data()), functions.second = functions.first + 0x200;
    cameraunlock::memory::ModuleMap module;
    module.base = functions.first, module.end = module.base + code.size(), module.code = {{module.base, module.end}};
    const auto gatherers = [&] { return eyes::LightGatherers(OwnMemory{}, functions, module); };
    CHECK(gatherers().empty());
    std::copy(loop.begin(), loop.end(), code.begin() + 0x80);
    CHECK((gatherers() == std::set<eyes::LightGatherer>{{functions.first, 0x10}}));
    std::copy(loop.begin(), loop.end(), code.begin() + 0x280);
    CHECK(gatherers().size() == 2);

    // A renderer whose frame is at +10h, as Unreal 4 has it, with two views that say they are that frame's.
    alignas(8) std::array<std::uintptr_t, 0x240 / 8> renderer{};
    std::uintptr_t left[4]{}, right[4]{};
    std::uintptr_t views[2] = {reinterpret_cast<std::uintptr_t>(left), reinterpret_cast<std::uintptr_t>(right)};
    const auto at = reinterpret_cast<std::uintptr_t>(renderer.data());
    auto& list = *reinterpret_cast<eyes::FrameViewList*>(&renderer[2]);
    list = {views, 2, 2};
    CHECK(!eyes::FrameOfTwoIn(OwnMemory{}, at));
    // Dead Island 2's views say it in their third field, and two views that say it in different ones are something else.
    left[2] = right[1] = at + 0x10;
    CHECK(!eyes::FrameOfTwoIn(OwnMemory{}, at));
    right[2] = at + 0x10;
    CHECK(eyes::FrameOfTwoIn(OwnMemory{}, at) == 0x10u);
    std::fill_n(left, 4, 0), std::fill_n(right, 4, 0);
    left[0] = right[0] = at + 0x10;
    CHECK(eyes::FrameOfTwoIn(OwnMemory{}, at) == 0x10u);

    int asked = 0;
    const auto frame = [&] { return ++asked, at + 0x10; };
    // Two emitters with a light each. Cascade's own gives every view a place, and says whose only in a list where that is begun.
    eyes::LightList lights{};
    int gathered = 0;
    const auto cascade = [&] {
        ++gathered;
        for (int light = 0; light < 2; ++light) {
            if (lights.whose.num) ++lights.whose.num;
            lights.places.num += list.num;
            ++lights.lights.num;
        }
    };
    CHECK(eyes::GatherReadable(lights, frame, cascade));
    CHECK(gathered == 2 && lights.lights.num == 2 && lights.places.num == 2 && !lights.whose.num && !lights.Unreadable() && list.num == 2);
    // A list that says whose they are, one without lights, and a frame of one view or three: gathered once and left as it is.
    lights = {{}, {}, {0, 1, 1}}, gathered = 0;
    asked = 0;
    CHECK(!eyes::GatherReadable(lights, frame, cascade) && gathered == 1 && lights.places.num == 4);
    CHECK(!asked);
    lights = {}, gathered = 0;
    CHECK(!eyes::GatherReadable(lights, [] { return std::uintptr_t{}; }, cascade) && gathered == 1 && lights.places.num == 4);
    // One begun after a light that says nothing: the table is shorter than the lights, and what is gathered again starts from nothing.
    lights = {}, gathered = 0;
    CHECK(eyes::GatherReadable(lights, frame, [&] {
        ++gathered, lights.lights.num += 2, lights.places.num += list.num + 1, ++lights.whose.num;
    }));
    CHECK(gathered == 2 && lights.lights.num == 2 && lights.places.num == 2 && lights.whose.num == 1 && !lights.Unreadable());
    lights = {}, gathered = 0;
    CHECK(!eyes::GatherReadable(lights, frame, [&] { ++gathered; }) && gathered == 1);
    for (const std::int32_t other : {1, 3}) {
        list.num = other, list.max = 4, lights = {}, gathered = 0;
        CHECK(!eyes::GatherReadable(lights, frame, cascade) && gathered == 1 && list.num == other && lights.places.num == 2 * other);
    }

    // Unreal 5.7's frame, which has a vtable before its views.
    renderer.fill(0);
    renderer[2] = 0x7ff612345678;
    auto& after = *reinterpret_cast<eyes::FrameViewList*>(&renderer[3]);
    after = {views, 2, 2};
    CHECK(eyes::FrameOfTwoIn(OwnMemory{}, at) == 0x10u);
    lights = {};
    CHECK(eyes::GatherReadable(lights, frame, [&] { ++lights.lights.num, lights.places.num += after.num; }));
    CHECK(lights.lights.num == 1 && lights.places.num == 1 && after.num == 2 && renderer[2] == 0x7ff612345678);
}

void TestHeadlessMap() {
    using Map = std::vector<std::int32_t>;
    // root 0, spine 1, neck 2, head 3, jaw 4, arm 5 (off the spine), tongue 6 (off the jaw), spare 7 (off the root).
    const std::vector<int> parents{-1, 0, 1, 2, 3, 1, 4, 0};
    std::string why;
    // The head and all under it follow the spare bone, and everything else itself.
    CHECK((first_person::HeadlessMap(parents, 3, 7, why) == Map{0, 1, 2, 7, 7, 5, 7, 7}));
    // A spare bone with bones of its own would take them with it, and one of the head's is no spare.
    CHECK(first_person::HeadlessMap(parents, 3, 1, why).empty() && !why.empty());
    CHECK(first_person::HeadlessMap(parents, 3, 6, why).empty());
    CHECK(first_person::HeadlessMap({-1, 0}, 1, 1, why).empty());
}

void TestFlag() {
    // Setting one of a mesh's shadow flags leaves the others in its byte alone.
    std::uint8_t object[2] = {0xff, 0xa1};
    const auto at = reinterpret_cast<std::uintptr_t>(object);
    const first_person::Flag flag{1, 0x04};
    CHECK(!flag.In(at));
    for (int twice = 0; twice < 2; ++twice) flag.Set(at, true);
    CHECK(flag.In(at));
    CHECK(object[1] == 0xa5);
    for (int twice = 0; twice < 2; ++twice) flag.Set(at, false);
    CHECK(!flag.In(at));
    CHECK(object[1] == 0xa1);
    CHECK(object[0] == 0xff);
}

void TestCopyTries() {
    using first_person::CopyTries;
    const CopyTries::Body body{0x1000, 7, 0x2000};
    CopyTries tries;
    CHECK(tries.May(body, 0));
    // One failure is not the last word, and is not tried again every frame either.
    tries.Failed(body, 100);
    CHECK(!tries.May(body, 116));
    CHECK(!tries.May(body, 100 + CopyTries::kWaitMs - 1));
    CHECK(tries.May(body, 100 + CopyTries::kWaitMs));
    // Another mesh, a new mesh at the same address and a new outfit are each a new body.
    CHECK(tries.May({0x3000, 7, 0x2000}, 116));
    CHECK(tries.May({0x1000, 8, 0x2000}, 116));
    CHECK(tries.May({0x1000, 7, 0x4000}, 116));
    // One that never lasts is given up, until the player leaves the eye.
    std::uint64_t now = 100;
    for (int i = 1; i < CopyTries::kMost; ++i) {
        now += CopyTries::kWaitMs;
        CHECK(tries.May(body, now));
        tries.Failed(body, now);
    }
    CHECK(!tries.May(body, now + 100 * CopyTries::kWaitMs));
    tries.Clear();
    CHECK(tries.May(body, now));
}

void TestFindBoneMap() {
    const OwnMemory mem;
    alignas(8) std::int32_t own[4] = {0, 1, 2, 3}, other[4] = {0, 1, 3, 3}, again[4] = {0, 1, 2, 3};
    const auto array = [](const std::int32_t* data, std::int32_t num) {
        return first_person::BoneMapArray{reinterpret_cast<std::uintptr_t>(data), num, 4};
    };
    std::string why;
    // The one array whose entries are their own indices, by where it is in the component.
    first_person::BoneMapArray component[4] = {array(other, 4), array(own, 3), array(own, 4), {}};
    const auto find = [&](std::size_t bones) {
        return first_person::FindBoneMap(mem, reinterpret_cast<std::uintptr_t>(component), sizeof component, bones, why);
    };
    CHECK(find(4) == 2 * sizeof(first_person::BoneMapArray));
    // Two that fit cannot be told apart, and none is written to.
    component[3] = array(again, 4);
    CHECK(!find(4).has_value() && !why.empty());
    component[2] = component[3] = {};
    CHECK(!find(4).has_value());
}

void TestHeldField() {
    using first_person::HeldField;
    HeldField f;
    // Nothing held: nothing to give back.
    CHECK(!first_person::LetGo(f, 0).has_value());
    first_person::Hold(f, 0);
    CHECK(f.held && f.game == 0);
    f.wrote = 1;
    // Our own write read back is not the game's.
    first_person::Hold(f, 1);
    CHECK(f.game == 0);
    // The game wrote its own value between our writes: that is its value now.
    first_person::Hold(f, 0.5);
    CHECK(f.game == 0.5);
    f.wrote = 1;
    const auto back = first_person::LetGo(f, 1);
    CHECK(back.has_value() && *back == 0.5);
    CHECK(!f.held);
    // A write of the game's own since our last is left alone.
    first_person::Hold(f, 0);
    f.wrote = 1;
    CHECK(!first_person::LetGo(f, 0).has_value());
}

void TestHeldMemory() {
    using first_person::HeldType;
    using K = HeldType::Kind;
    std::string why;
    CHECK(!first_person::HeldTypeOf("StrProperty").has_value());
    CHECK(!first_person::HeldTypeOf("EnumProperty").has_value());
    const HeldType b = *first_person::HeldTypeOf("BoolProperty");
    std::uint8_t bits[8] = {0x05, 0xaa};
    CHECK(first_person::ReadHeld(bits, b, 0x02) == 0);
    first_person::WriteHeld(bits, b, 0x02, 1);
    CHECK(bits[0] == 0x07 && bits[1] == 0xaa && first_person::ReadHeld(bits, b, 0x02) == 1);
    first_person::WriteHeld(bits, b, 0x04, 0);
    CHECK(bits[0] == 0x03);
    CHECK(first_person::Fits(b, 1, why) && !first_person::Fits(b, 2, why) && !first_person::Fits(b, 0.5, why));
    // Each integer writes its own width and nothing past it.
    std::uint8_t ints[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0x5a};
    const HeldType i16 = *first_person::HeldTypeOf("Int16Property");
    CHECK(i16.kind == K::Signed && i16.width == 2);
    first_person::WriteHeld(ints, i16, 0, -2);
    CHECK(ints[0] == 0xfe && ints[1] == 0xff && ints[2] == 0 && first_person::ReadHeld(ints, i16, 0) == -2);
    const HeldType u8 = *first_person::HeldTypeOf("ByteProperty");
    first_person::WriteHeld(ints + 4, u8, 0, 200);
    CHECK(ints[4] == 200 && ints[5] == 0 && first_person::ReadHeld(ints + 4, u8, 0) == 200);
    CHECK(first_person::Fits(u8, 255, why) && !first_person::Fits(u8, 256, why) && !first_person::Fits(u8, -1, why));
    CHECK(!first_person::Fits(i16, 1.5, why) && first_person::Fits(i16, -32768, why) && !first_person::Fits(i16, 32768, why));
    const HeldType i64 = *first_person::HeldTypeOf("Int64Property");
    first_person::WriteHeld(ints, i64, 0, -3);
    CHECK(first_person::ReadHeld(ints, i64, 0) == -3 && ints[8] == 0x5a);
    CHECK(!first_person::Fits(i64, 1e30, why));
    const HeldType f32 = *first_person::HeldTypeOf("FloatProperty");
    first_person::WriteHeld(ints, f32, 0, 0.25);
    CHECK(first_person::ReadHeld(ints, f32, 0) == 0.25 && first_person::Fits(f32, -7.5, why));
    CHECK(!first_person::Fits(f32, 1e39, why) && first_person::Fits(*first_person::HeldTypeOf("DoubleProperty"), 1e39, why));
}

}  // namespace

// A window that is not there yet is looked for again a quarter second on, however often the
// game asks in between.
void TestLookDue() {
    std::atomic<std::uint64_t> last{0};
    CHECK(LookDue(last, 100'000, 250));
    int looks = 0;
    for (std::uint64_t now = 100'016; now <= 101'000; now += 16) looks += LookDue(last, now, 250);
    CHECK(looks == 3);
}

// The way a character's torso points with the game letting it aim 45 degrees off the legs, as The
// Ascent does: the view starts there, and not along the legs.
void TestTorsoYaw() {
    using uht::steering::TorsoYaw;
    CHECK(Near(TorsoYaw(85.8, 130.8, 45), 130.8));
    CHECK(Near(TorsoYaw(0, -30, 45), -30));
    CHECK(Near(TorsoYaw(0, 120, 45), 45));  // still turning to the aim
    CHECK(Near(TorsoYaw(170, -160, 45), -160));
    CHECK(Near(TorsoYaw(-170, 100, 45), 145));
    CHECK(Near(TorsoYaw(90, 130, 0), 90));
}

namespace {

// 3D that cannot be drawn for now says so once it has lasted, and is back with the first frame that can be.
void TestWaiting() {
    eyes::Waiting w;
    std::uint64_t now = 5000;
    int told = 0;
    for (int i = 0; i < 120; ++i) told += w.Frame(now += 16);
    CHECK(told == 0 && !w.Over());
    for (int i = 0; i < 100000; ++i) told += w.Frame(now += 16);
    CHECK(told == 1 && !w.Tell(now));
    CHECK(w.Over() && !w.Over());
    // A menu that is left before then is not worth a word, however many of them there are.
    for (int menu = 0; menu < 100; ++menu) {
        for (int i = 0; i < 120; ++i) CHECK(!w.Frame(now += 16));
        CHECK(!w.Over());
    }
    CHECK(w.Tell(now) && !w.Tell(now) && !w.Frame(now) && w.Over());
    // On and off every second for ten minutes, it is a line of each a minute.
    int back = 0;
    told = 0;
    for (int i = 0; i < 600; ++i) told += w.Tell(now += 1000), back += w.Over();
    CHECK(told == 10 && back == 10);
}

// Which scene a frame had, and whose.
void TestFrameViews() {
    using eyes::FrameViews;
    using eyes::Scene;
    CHECK(FrameViews(true).Result() == Scene::None && !FrameViews(true).Replaced() && !FrameViews().Whole());
    FrameViews right(true);
    CHECK(!right.Asked(true, true, false) && right.Asked(true, true, true));
    right.WorkedOut(true);
    CHECK(right.Result() == Scene::Right && right.Elsewhere() && !right.Replaced());
    FrameViews map(true);
    map.Asked(true, true, true);
    map.WorkedOut(false);
    CHECK(map.Result() == Scene::Wrong && !map.Elsewhere());
    FrameViews elsewhere(true);
    elsewhere.Asked(true, true, false);
    CHECK(elsewhere.Result() == Scene::Wrong && elsewhere.Elsewhere() && !elsewhere.Replaced());
    // Asked for and not given, as while a level loads.
    FrameViews none(true);
    none.Asked(true, true, true);
    CHECK(none.Result() == Scene::None);
    // Two players on one screen are both asked for, and one that is asked for alone has taken the other's place. In the
    // frame in which the function was found, on the first one's call, that one is not seen.
    FrameViews two(true), replaced(true), found(false);
    CHECK(two.Asked(true, true, true) && !two.Asked(true, false, true));
    replaced.Asked(true, false, true);
    found.Asked(true, false, true);
    CHECK(!two.Replaced() && replaced.Replaced() && !found.Replaced());
    CHECK(replaced.Result() == Scene::None);
    // What a worker thread asks for is not the frame's, whatever it is.
    FrameViews worker(true);
    for (const bool player : {true, false})
        for (const bool viewport : {true, false}) CHECK(!worker.Asked(false, player, viewport));
    CHECK(worker.Result() == Scene::None && !worker.Elsewhere() && !worker.Replaced());
}

// The game's frames, 60 a second, as Stereo::Draw goes through them.
struct FakeFrames {
    using Scene = eyes::Scene;
    using Step = eyes::Trust::Step;
    eyes::Frames<4> frames;
    eyes::Candidates<4> candidates;
    std::uint64_t now = 100000;
    bool wanted = true, live = true, other = false;
    // The functions that are on the stack in a view call, in that order, and the one a scene's view comes through.
    std::vector<std::size_t> seen{0};
    std::size_t right = 0;
    std::optional<std::size_t> taken;
    std::size_t next = 0;  // the slot
    int stereo = 0, takes = 0, gaveBack = 0, told = 0;

    // What came through the function that is taken, of a scene that is to be `scene`.
    eyes::FrameViews Views(Scene scene, bool whole) const {
        eyes::FrameViews v(whole);
        if (taken != right) return v;
        v.Asked(true, !other, true);
        if (scene != Scene::None && !other) v.WorkedOut(scene == Scene::Right);
        return v;
    }
    // `flat` and `in3d` are what comes of the scene either way. With `calls` something asks for a view, which is what
    // a function can be taken from.
    void Frame(Scene flat, Scene in3d, bool calls = true) {
        now += 16;
        const Step step = frames.Next(wanted, taken.has_value(), live, now);
        if (step == Step::LetGo || step == Step::LookAgain) {
            gaveBack += taken.has_value();
            if (step == Step::LookAgain) told += candidates.ShowedNothing(*taken, now);
            taken.reset();
            live = true;
        }
        std::optional<std::size_t> slot;
        if (step == Step::Stereo) {
            slot = std::exchange(next, (next + 1) % 4);
            if (frames.Unseen(*slot, now)) slot.reset();
        }
        const bool whole = taken.has_value();
        if (!taken && wanted && calls)
            for (const std::size_t f : seen) {
                if (taken || !candidates.Takes(f, now)) continue;
                taken = f;
                ++takes;
                frames.Taken(now);
            }
        stereo += slot.has_value();
        if (frames.Drawn(Views(slot ? in3d : flat, whole), slot, now) == eyes::Frames<4>::After::Right) candidates.Showed(*taken);
    }
    // How many of `n` such frames were in 3D.
    int Run(int n, Scene flat, Scene in3d, bool calls = true) {
        const int before = stereo;
        for (int i = 0; i < n; ++i) Frame(flat, in3d, calls);
        return stereo - before;
    }
};
constexpr auto kNone = eyes::Scene::None, kRight = eyes::Scene::Right, kWrong = eyes::Scene::Wrong;

// From the first frame of each level until play has gone on for a second and 30 frames.
void TestLevelHold() {
    using Controller = eyes::LevelHold::Controller;
    eyes::LevelHold hold;
    std::uint64_t ms = 5000;
    // How many frames `every` ms apart are flat, up to 1000.
    const auto flat = [&](const Controller& c, std::uint64_t every) {
        int n = 0;
        while (n < 1000 && hold.Holds(c, ms += every)) ++n;
        return n;
    };
    const Controller first{0x2000, 8, 0x9000};
    CHECK(flat({}, 16) == 1000 && flat(first, 16) == 1000 && !hold.Began(first));
    hold.Begin(first);
    CHECK(hold.Began(first) && flat(first, 16) == 63);
    // Play goes on, and is reported again.
    hold.Begin(first);
    CHECK(flat(first, 16) == 0);
    // Seconds go by before the first frame, and with each of the frames.
    const Controller slow{0x2100, 3, 0x9000};
    hold.Begin(slow);
    ms += 60000;
    CHECK(flat(slow, 2000) == 30);
    // The next level's is new, in one of these ways even where it is made in the dead one's place.
    for (const Controller& next : {Controller{0x3000, 8, 0x9000}, Controller{0x2000, 9, 0x9000}, Controller{0x2000, 8, 0xa000}}) {
        hold.Begin(first);
        CHECK(flat(first, 100) == 30 && flat(next, 16) == 1000);
        hold.Begin(next);
        CHECK(flat(next, 100) == 30 && flat(next, 16) == 0);
    }
    hold.Begin({});
    CHECK(flat({}, 16) == 1000);
}

// A frame of the game's that has no scene takes nothing from 3D, and a scene is in 3D from its third frame on.
void TestTrustedScene() {
    FakeFrames f;
    CHECK(f.Run(1000, kNone, kNone, false) == 0 && f.takes == 0);
    CHECK(f.Run(100, kRight, kRight) == 98 && f.takes == 1);
    CHECK(f.Run(100000, kNone, kNone, false) == 100000);
    CHECK(f.Run(100, kRight, kRight) == 100 && f.takes == 1 && f.gaveBack == 0);
    // The game has another player: all is given back, and started again.
    f.live = false;
    CHECK(f.Run(100, kRight, kRight) == 98 && f.takes == 2 && f.gaveBack == 1);
    // The same for one who is drawn in place of the first, who is still there.
    f.other = true;
    f.Frame(kRight, kRight);
    f.other = false;
    CHECK(f.Run(100, kRight, kRight) == 98 && f.takes == 3 && f.gaveBack == 2);
    f.wanted = false;
    CHECK(f.Run(100, kRight, kRight) == 0 && f.takes == 3 && f.gaveBack == 3);
    f.wanted = true;
    CHECK(f.Run(100, kRight, kRight) == 98 && f.told == 0);
}

// A scene that is wrong from its first frame on is never drawn into the stand-in, however long it is, and what was
// taken is given back and looked for again every three seconds, not in every frame.
void TestNeverTrusted() {
    FakeFrames f;
    CHECK(f.Run(10 * 60 * 60, kWrong, kWrong) == 0);
    CHECK(f.gaveBack > 150 && f.gaveBack < 200 && f.takes - f.gaveBack <= 1 && f.told == 1);
    // Whatever was wrong with it is over, and 3D is there a second later at most.
    CHECK(f.Run(200, kRight, kRight) >= 134);
}

// A scene that turns wrong, as for a map or a camera of another kind, is flat after two seconds.
void TestScenesTurnWrong() {
    FakeFrames f;
    f.Run(100, kRight, kRight);
    CHECK(f.Run(100000, kWrong, kWrong) == 120);
    CHECK(f.gaveBack > 0);
    CHECK(f.Run(200, kRight, kRight) >= 134);
    // Wrong for longer than that and over, with what was taken still held: it is back at once.
    CHECK(f.Run(150, kWrong, kWrong) == 120);
    const int gaveBack = f.gaveBack;
    CHECK(f.Run(100, kRight, kRight) >= 98 && f.gaveBack == gaveBack);
    // A few wrong ones now and then do no harm, but a menu between them does not make them few.
    for (int i = 0; i < 100; ++i) {
        CHECK(f.Run(100, kWrong, kWrong) == 100);
        CHECK(f.Run(1, kRight, kRight) == 1);
    }
    CHECK(f.Run(100, kWrong, kWrong) == 100 && f.Run(50, kNone, kNone, false) == 50 && f.Run(100, kWrong, kWrong) == 20);
}

// Right in the game's own viewport and wrong in ours, as a map or a scope may be: it is tried again now and then, for a
// few frames, and less often at first.
void TestWrongIn3dAlone() {
    FakeFrames f;
    const int minute = 60 * 60, hour = 60 * minute;
    const int first = f.Run(minute, kRight, kWrong);
    CHECK(first >= 120 + 12 * 3 && first <= 120 + 12 * 4);
    const int later = f.Run(hour, kRight, kWrong);
    CHECK(later > 12 * 100 && later <= 12 * 121);
    // While it is flat the function is known to be the right one, and stays.
    CHECK(f.takes == 1 && f.gaveBack == 0);
    // However long it was looked at, 3D is back within half a minute of its end, and stays.
    f.Run(static_cast<int>(30000 / 16) + 2, kRight, kRight);
    CHECK(f.Run(1000, kRight, kRight) == 1000);
    CHECK(f.Run(150, kWrong, kWrong) == 120 && f.Run(100, kRight, kRight) >= 98);
}

// A menu that asks for a view without a scene may have another function taken for the one that works out the views,
// and that one may be on the stack in the game as well, before the right one.
void TestWrongFunctionTaken() {
    for (const std::vector<std::size_t>& seen : {std::vector<std::size_t>{1, 0}, {1, 2, 3, 0}, {0, 1}}) {
        FakeFrames f;
        f.seen = seen;
        // In the menu nothing comes through any of them, for an hour. Each has a line in the log and no more.
        CHECK(f.Run(60 * 60 * 60, kNone, kNone) == 0 && f.takes > 100 && f.told == static_cast<int>(seen.size()));
        // In the game the right one has its turn after the others at the latest.
        const int longest = static_cast<int>(seen.size() * 3000 / 16) + 10;
        CHECK(f.Run(longest + 100, kRight, kRight) >= 90 && f.taken == 0u);
        const int takes = f.takes;
        CHECK(f.Run(10000, kRight, kRight) == 10000 && f.takes == takes);
    }
    // Seen by itself, the right one is not struck off for a menu or a load that has no scene.
    FakeFrames alone;
    CHECK(alone.Run(100000, kNone, kNone) == 0 && alone.told == 1);
    CHECK(alone.Run(200, kRight, kRight) >= 134);
    // Others that showed nothing are never tried before one that is not known yet.
    eyes::Candidates<4> c;
    CHECK(c.Takes(0, 1000) && c.ShowedNothing(0, 1000) && c.Takes(1, 1001) && !c.Takes(0, 1999) && c.Takes(0, 2000));
    CHECK(c.ShowedNothing(1, 3000) && !c.Takes(1, 4999) && c.Takes(0, 4000) && c.Takes(1, 5000));
    CHECK(!c.ShowedNothing(0, 6000) && c.Takes(1, 7000) && !c.Takes(0, 7000));
    c.Showed(0);
    CHECK(c.Takes(0, 6001));
}

// A view that is worked out by a function nobody knows of shows only in the renderer asking for its picture, a few
// frames after. A menu's frame has no picture that is asked for.
void TestUnseenScenes() {
    for (const bool scene : {true, false}) {
        eyes::Frames<4> frames;
        const eyes::FrameViews none(true);
        eyes::FrameViews right(true);
        right.Asked(true, true, true);
        right.WorkedOut(true);
        frames.Taken(1000);
        frames.Drawn(right, std::nullopt, 1000);
        int drawn = 0;
        for (; drawn < 1000 && frames.Draws(); ++drawn) {
            const std::size_t slot = static_cast<std::size_t>(drawn % 4);
            if (frames.Unseen(slot, 1000)) break;
            frames.Drawn(none, slot, 1000);
            // The renderer is two frames behind, and asks more than once.
            if (scene && drawn >= 2) frames.Asked((slot + 2) % 4), frames.Asked((slot + 2) % 4);
        }
        CHECK(scene ? drawn > 120 && drawn < 130 && !frames.Draws() : drawn == 1000 && frames.Draws());
    }
    // One that was worked out is asked for as well, and is no such scene.
    eyes::UnseenScenes<4> unseen;
    unseen.Drawn(1, false);
    unseen.Asked(1);
    CHECK(!unseen.Reuse(1));
    unseen.Drawn(1, true);
    unseen.Asked(1);
    CHECK(unseen.Reuse(1) && !unseen.Reuse(1));
    // The game shows something else than the scene, for as long as it likes.
    unseen.Drawn(1, true);
    CHECK(!unseen.Reuse(1));
}

// Each frame with a scene is asked for once for the first time, however many without one went by since the last, and so
// also where it has the slot that one had.
void TestFirstAsked() {
    for (int menu = 0; menu < 9; ++menu) {
        eyes::Frames<4> frames;
        std::size_t slot = 0;
        for (int i = 0; i < 5; ++i) {
            frames.Unseen(slot, 1000);
            CHECK(frames.Asked(slot) && !frames.Asked(slot) && !frames.Asked(slot));
            slot = (slot + 1) % 4;
            for (int n = 0; n < menu; ++n) frames.Unseen(std::exchange(slot, (slot + 1) % 4), 1000);
        }
    }
}

// The engine has its own back: 3D is off then, or flat for a map that is looked at for long, which is no line of its own.
void TestGivenBack() {
    eyes::Given g;
    CHECK(!g.Off(false));
    g.Something();
    CHECK(g.Off(false) && !g.Off(false));
    g.Something();
    CHECK(!g.Off(true) && !g.Off(false));
}

// Where a detour goes on to is the same for good: a worker thread may be on its way through it.
void TestOriginals() {
    eyes::Originals<2> o;
    CHECK(o.DetourFor(0x10) == 0u && o.DetourFor(0x20) == 1u && o.DetourFor(0x10) == 0u);
    CHECK(!o.DetourFor(0x30) && o.Of(0) == 0x10 && o.Of(1) == 0x20 && o.DetourFor(0x20) == 1u);
    CHECK(!o.Round(1) && o.Call(1) == 0x20);
    o.SetRound(1, 0x2000);
    CHECK(o.Round(1) == 0x2000 && o.Call(1) == 0x2000 && o.Of(1) == 0x20 && o.DetourFor(0x20) == 1u && o.Call(0) == 0x10);
}

void TestOverridden() {
    std::printf("-- the engine's function where the game's class has one of its own\n");
    const std::vector<std::uintptr_t> engines{1, 2, 3}, games{1, 20, 3, 40};
    CHECK(eyes::Overridden(games, engines, 1) == 2);
    CHECK(!eyes::Overridden(games, engines, 0) && !eyes::Overridden(games, engines, 3) && !eyes::Overridden(games, engines, 4));
    CHECK(!eyes::Overridden(games, {}, 1) && !eyes::Overridden(engines, engines, 1));
}

void TestAsksEngine() {
    std::printf("-- whose function works out the player's projection\n");
    CHECK(eyes::AsksEngine(true, false) && eyes::AsksEngine(true, true) && eyes::AsksEngine(false, true));
    CHECK(!eyes::AsksEngine(false, false));
}

void TestByPanel() {
    std::printf("-- who is told the view through the HUD's panel\n");
    const auto told = [](std::int64_t seen, std::int64_t now, bool inDraw, bool picks, bool marks) {
        return headset::ByPanel(seen, now, inDraw, [&] { return picks; }, [&] { return marks; });
    };
    CHECK(told(7, 8, false, false, true));
    CHECK(!told(7, 8, false, false, false));
    CHECK(told(7, 7, false, false, false));
    CHECK(!told(7, 9, false, false, true));
    CHECK(!told(7, 8, false, true, true) && !told(7, 7, false, true, false));
    CHECK(!told(7, 8, true, false, true) && !told(7, 7, true, false, true));
}

void TestOnlyAt() {
    std::printf("-- the one place a word is in\n");
    const std::vector<std::uintptr_t> words{7, 8, 9, 8};
    CHECK(eyes::OnlyAt(words, 7) == 0u && eyes::OnlyAt(words, 9) == 2u);
    CHECK(!eyes::OnlyAt(words, 8) && !eyes::OnlyAt(words, 10) && !eyes::OnlyAt({}, 7));
}

void TestLent() {
    std::printf("-- a pointer of the engine's that is another for a while\n");
    int own = 0, ours = 0, another = 0;
    void* held = &own;
    eyes::Lent lent;
    lent.Return();
    CHECK(held == &own);
    lent.Lend(&held, &own, &ours);
    CHECK(held == &ours);
    lent.Return();
    CHECK(held == &own);
    held = &ours;
    lent.Return();  // given back once
    CHECK(held == &ours);
    held = &another;
    lent.Lend(&held, &own, &ours);
    CHECK(held == &another);
    lent.Return();
    CHECK(held == &another);
    held = &own;
    lent.Lend(&held, &own, &ours);
    held = &another;  // the engine has a new one
    lent.Return();
    CHECK(held == &another);
}

void TestUnderDraw() {
    std::printf("-- the functions between Draw and the player's view\n");
    using Functions = std::vector<std::uintptr_t>;
    constexpr std::uintptr_t view = 1, projection = 2, calc = 3, draw = 4, games = 5, ours = 0, viewport = 6, helper = 7;
    // Edith Finch (4.12): GetViewPoint, GetProjectionData, CalcSceneView, Draw.
    CHECK(eyes::UnderDraw(Functions{view, projection, calc, draw, ours, viewport}, draw) == (Functions{calc, projection, view}));
    CHECK(eyes::UnderDraw(Functions{view, calc, draw, ours, viewport}, draw) == (Functions{calc, view}));
    CHECK(eyes::UnderDraw(Functions{view, view, calc, draw, ours}, draw) == (Functions{calc, view}));
    // A game's own Draw that calls the engine's, itself or through another function of the game's, which is not to be
    // detoured as if it worked out a view.
    CHECK(eyes::UnderDraw(Functions{view, calc, draw, games, ours}, draw) == (Functions{calc, view}));
    CHECK(eyes::UnderDraw(Functions{view, calc, draw, helper, games, ours}, draw) == (Functions{calc, view}));
    // A game's own Draw that never comes to the engine's, which is then what was found as Draw.
    CHECK(eyes::UnderDraw(Functions{view, calc, helper, games, ours}, games) == (Functions{helper, calc, view}));
    // CalcSceneView itself is the player's outermost function where it is virtual.
    CHECK(eyes::UnderDraw(Functions{calc, draw, ours, viewport}, draw) == Functions{calc});
    // A view that is not asked for from inside our Draw.
    CHECK(eyes::UnderDraw(Functions{view, calc, draw, viewport}, draw).empty());
    CHECK(eyes::UnderDraw(Functions{ours, viewport}, draw).empty() && eyes::UnderDraw(Functions{}, draw).empty());
}

// An upscaler of the engine's, whose vtable begins with its deleting destructor.
struct FakeUpscaler {
    const void* const* vtable;
    int deleted = 0;
};
void __fastcall DeleteFake(FakeUpscaler* self, unsigned andFree) { self->deleted += andFree == 1 ? 1 : 100; }
const void* const g_fakeUpscaler[] = {reinterpret_cast<const void*>(&DeleteFake)};

void TestOneByOne() {
    std::printf("-- each eye as a frame of its own\n");
    constexpr std::uintptr_t kLeftView = 11, kRightView = 22, kBoth = 77, kRights = 88;
    constexpr std::size_t kInto = 4, kUpscaler = 0x168 / sizeof(std::uintptr_t);
    std::uintptr_t views[4] = {kLeftView, kRightView, 0, 0};
    // A frame of UE 5.7, which begins with a vtable, and what is on the stack after it.
    std::array<std::uintptr_t, 0x180 / sizeof(std::uintptr_t)> family{};
    family[0] = reinterpret_cast<std::uintptr_t>(&g_fakeUpscaler);
    auto& list = *reinterpret_cast<eyes::FrameViewList*>(&family[1]);
    list = {views, 2, 4};
    const auto at = reinterpret_cast<std::uintptr_t>(family.data());
    const std::set<std::size_t> upscalers{0x168, 0x170, 0x178};

    struct Seen {
        std::uintptr_t view, into, upscaler, other;
        bool operator==(const Seen&) const = default;
    };
    std::vector<Seen> drawn;
    FakeUpscaler games{g_fakeUpscaler}, given[2] = {{g_fakeUpscaler}, {g_fakeUpscaler}};
    const auto render = [&] {
        CHECK(list.num == 1);
        drawn.push_back({list.views[0], family[kInto], family[kUpscaler], family[8]});
        family[kUpscaler] = reinterpret_cast<std::uintptr_t>(&given[drawn.size() - 1]);
        family[8] = 5;
    };
    family[kInto] = kBoth;
    family[kUpscaler + 1] = reinterpret_cast<std::uintptr_t>(&games);
    CHECK(eyes::OneByOne({at, kLeftView, kRightView, &family[kInto], kRights}, upscalers, render));
    // The right eye has a target of its own, and no upscaler of the left one's. What else a frame has come by is its own.
    CHECK(drawn == (std::vector<Seen>{{kLeftView, kBoth, 0, 0}, {kRightView, kRights, 0, 5}}));
    CHECK(family[kInto] == kBoth && list.num == 2 && list.max == 4 && views[0] == kLeftView && views[1] == kRightView);
    // The left eye's upscaler is gone, the frame deletes the other at its end, and neither is one the game gave it.
    CHECK(given[0].deleted == 1 && given[1].deleted == 0 && games.deleted == 0);
    CHECK(family[kUpscaler] == reinterpret_cast<std::uintptr_t>(&given[1]) && family[kUpscaler + 1] == reinterpret_cast<std::uintptr_t>(&games));

    // Both into one picture, in an engine whose frames have no upscalers.
    drawn.clear();
    CHECK(eyes::OneByOne({at, kLeftView, kRightView}, {}, render) && drawn.size() == 2 && drawn[1].view == kRightView && drawn[1].into == kBoth);
    CHECK(given[0].deleted == 1);

    // Another frame's: a second player's view, or one eye's alone.
    drawn.clear();
    CHECK(!eyes::OneByOne({at, kRightView, kLeftView}, {}, render));
    list.num = 1;
    CHECK(!eyes::OneByOne({at, kLeftView, kRightView}, {}, render));
    list.num = 3;
    CHECK(!eyes::OneByOne({at, kLeftView, kRightView}, {}, render) && drawn.empty() && list.num == 3);

    // The list at a frame's start, with views in it and empty, and after a vtable.
    eyes::FrameViewList older{views, 2, 4}, none{nullptr, 0, 0};
    CHECK(&eyes::ViewsOf(reinterpret_cast<std::uintptr_t>(&older)) == &older);
    CHECK(&eyes::ViewsOf(reinterpret_cast<std::uintptr_t>(&none)) == &none);
    CHECK(&eyes::ViewsOf(at) == &list);

    // What the frame is drawn into, and one that says nothing of it but past its first fields.
    std::array<std::uintptr_t, 0x100 / sizeof(std::uintptr_t) + 1> fields{};
    const auto frame = reinterpret_cast<std::uintptr_t>(fields.data());
    CHECK(!eyes::RenderTargetIn(frame, kBoth));
    fields[fields.size() - 1] = kBoth;
    CHECK(!eyes::RenderTargetIn(frame, kBoth));
    fields[fields.size() - 2] = kBoth;
    CHECK(eyes::RenderTargetIn(frame, kBoth) == &fields[fields.size() - 2]);
    fields[4] = kBoth;
    CHECK(eyes::RenderTargetIn(frame, kBoth) == &fields[4]);
}

// The game's functions are 100 and up, by hundreds, and everything else is ours.
void TestGamesBetweenOurs() {
    const auto root = [](std::uintptr_t at) { return at < 100 ? 0 : at / 100 * 100; };
    const auto between = [&](std::vector<std::uintptr_t> at) {
        std::vector<void*> callers;
        for (const std::uintptr_t a : at) callers.push_back(reinterpret_cast<void*>(a));
        return eyes::GamesBetweenOurs(std::span<void* const>(callers), root);
    };
    using Functions = std::vector<std::uintptr_t>;
    CHECK(between({1, 2, 310, 420, 3, 530, 640}) == (Functions{300, 400}));
    // The game's own Draw has ended by jumping to the engine's.
    CHECK(between({1, 2, 310, 3, 530, 640}) == (Functions{300}));
    // Our call of the game's Draw is past the callers that were asked for, or there are none of the game's.
    CHECK(between({1, 2, 310, 420, 530}).empty());
    CHECK(between({1, 2}).empty() && between({}).empty());
}

void TestEmptyEngineField() {
    std::printf("-- the engine's field that keeps the eyes' picture\n");
    std::map<std::string, std::uintptr_t> engine;
    const auto found = [&]() -> std::string {
        const char* const name = eyes::EmptyEngineField([&](const char* asked) -> std::optional<std::uintptr_t> {
            const auto at = engine.find(asked);
            return at == engine.end() ? std::nullopt : std::optional(at->second);
        });
        return name ? name : "none";
    };
    engine = {{"GameSingleton", 0}, {"DebugEditorMaterial", 0}, {"LevelColorationLitMaterial", 0}};
    CHECK(found() == "GameSingleton");
    engine["GameSingleton"] = 0x1000;
    CHECK(found() == "DebugEditorMaterial");
    // Deep Rock Galactic, Unreal 4.27: a singleton of its own, and no DebugEditorMaterial at all.
    engine.erase("DebugEditorMaterial");
    CHECK(found() == "LevelColorationLitMaterial");
    engine["LevelColorationLitMaterial"] = 0x2000;
    CHECK(found() == "none");
    // Ethan Carter needs two and has both of these, and neither of the others.
    engine["LevelColorationUnlitMaterial"] = 0;
    CHECK(found() == "LevelColorationUnlitMaterial");
    // Still Wakes the Deep, Unreal 5.4: all of those are filled.
    engine["LevelColorationUnlitMaterial"] = 0x3000;
    engine["ConstraintLimitMaterial"] = 0;
    CHECK(found() == "ConstraintLimitMaterial");
    engine["ConstraintLimitMaterialPrismatic"] = 0;
    CHECK(found() == "ConstraintLimitMaterialPrismatic");
    engine = {{"GameSingleton", 0x1000}, {"PreviewShadowsIndicatorMaterial", 0}};
    CHECK(found() == "none");
}

// The second player lives by the picture that the engine's field points at.
void TestKeptObjects() {
    std::uintptr_t engine[2] = {};
    const auto field = [&](int i) { return reinterpret_cast<std::uintptr_t>(&engine[i]); };
    eyes::KeptObjects k;
    CHECK(!k.Alive() && k.Asks(0));
    // Refused the first picture: there is no player to use again, and the engine is asked a second later.
    k.Refused(5000);
    CHECK(!k.Alive() && !k.Player() && !k.Any() && !k.Asks(5999) && k.Asks(6000));
    k.Keep(0x200, field(0), 0x201);
    CHECK(engine[0] == 0x201 && k.Alive() && k.Player() == 0x200 && k.Any() && k.Asks(6000));
    // Refused one of another size: the last one is still there.
    k.Refused(9000);
    CHECK(k.Alive() && k.Player() == 0x200 && engine[0] == 0x201 && !k.Asks(9999));
    k.Keep(0x202);
    CHECK(engine[0] == 0x202 && k.Alive());
    // The game puts an object of its own there: the player is gone with the picture, and the field is the game's.
    engine[0] = 0x999;
    // The picture is outdated once the engine has thrown it away, and both are made again.
    CHECK(eyes::Outdated({1280, 720}, {1280, 720}, false) && !eyes::Outdated({1280, 720}, {1280, 720}, true));
    CHECK(eyes::AgainAtOnce(true, true) && !eyes::AgainAtOnce(false, true) && !eyes::AgainAtOnce(true, false));
    CHECK(eyes::Outdated({1280, 720}, {1280, 800}, true) && eyes::Outdated({1280, 720}, {1290, 720}, true));
    CHECK(!k.Alive() && !k.Player() && !k.Any());
    k.LetGo();
    CHECK(engine[0] == 0x999);
    // Let go of, neither is used again: the engine has thrown both away by the time 3D is back.
    k.Keep(0x300, field(1), 0x301);
    k.LetGo();
    CHECK(engine[1] == 0 && !k.Any() && !k.Alive() && !k.Player());
    k.Keep(0x400, field(1), 0x401);
    engine[1] = 0x998;
    k.LetGo();
    CHECK(engine[1] == 0x998 && !k.Any());
}

// Where the picture's outer is not the second player, that player has a field of its own.
void TestKeptPlayer() {
    std::uintptr_t engine[2] = {};
    const auto field = [&](int i) { return reinterpret_cast<std::uintptr_t>(&engine[i]); };
    eyes::KeptObjects k;
    k.Keep(0x200, field(0), 0x201, field(1));
    CHECK(engine[0] == 0x201 && engine[1] == 0x200 && k.Alive());
    k.Keep(0x202);
    CHECK(engine[0] == 0x202 && engine[1] == 0x200 && k.Alive());
    k.LetGo();
    CHECK(engine[0] == 0 && engine[1] == 0 && !k.Alive());
    // Either one that the game takes for itself ends both, and stays the game's.
    k.Keep(0x300, field(0), 0x301, field(1));
    engine[1] = 0x999;
    k.Refused(5000);
    CHECK(!k.Alive() && !k.Player() && engine[0] == 0 && engine[1] == 0x999 && !k.Asks(5999));
    k = {};
    engine[1] = 0;
    k.Keep(0x300, field(0), 0x301, field(1));
    engine[0] = 0x998;
    CHECK(!k.Alive() && engine[0] == 0x998 && engine[1] == 0);
}

void TestAddedPlayer() {
    std::printf("-- a player that the engine is made to add, and taken out of the game again\n");
    const std::uintptr_t held[4] = {0x100, 0x200, 0x300, 0};
    struct {
        const std::uintptr_t* data;
        std::int32_t num, max;
    } players{held, 2, 4};
    const auto array = reinterpret_cast<std::uintptr_t>(&players);
    CHECK(eyes::TakeAdded(array, 1) == 0x200 && players.num == 1);
    // None was added, as where the screen has all the players it takes, or more than ours.
    CHECK(!eyes::TakeAdded(array, 1) && players.num == 1);
    players.num = 3;
    CHECK(!eyes::TakeAdded(array, 1) && players.num == 3 && !eyes::TakeAdded(array, -1));

    struct alignas(8) Player {
        std::uint64_t before = 7;
        float width = 1, height = 1;     // of the screen
        float half = 1, origin = 0;      // a float beside a zero reads as a low address
        std::uint64_t list = 0x253'5BBF'2A80, none = 0;
    } p;
    eyes::AsItWas was(reinterpret_cast<std::uintptr_t>(&p), sizeof p);
    CHECK(was.PutBack().empty());
    p.height = p.half = 0.5f;
    p.list += 0x40, p.none = 0x253'5BBF'2B00;  // the engine has moved one list and begun another
    CHECK(was.PutBack() == (std::vector<std::size_t>{8, 16}));
    CHECK(p.height == 1 && p.half == 1 && p.before == 7 && p.list == 0x253'5BBF'2AC0 && p.none == 0x253'5BBF'2B00);
}

bool Is(const cu::FVector& a, const cu::FVector& b, double tolerance = 1e-3) {
    return Near(a.X, b.X, tolerance) && Near(a.Y, b.Y, tolerance) && Near(a.Z, b.Z, tolerance);
}

// A turn by `deg` about one of OpenXR's axes, by the right hand.
void SetTurn(vr::Pose& pose, int axis, double deg) {
    const double half = deg * 3.14159265358979323846 / 360;
    pose.turn[0] = pose.turn[1] = pose.turn[2] = 0;
    pose.turn[axis] = static_cast<float>(std::sin(half));
    pose.turn[3] = static_cast<float>(std::cos(half));
}

vr::View StandingView() {
    vr::View v;
    v.id = 7;
    v.width = 1000, v.height = 1100;
    v.head.turn[3] = 1;
    for (int eye = 0; eye < 2; ++eye) {
        v.eyes[eye].fromHead.turn[3] = 1;
        v.eyes[eye].fromHead.at[0] = eye ? 0.032f : -0.032f;
    }
    v.eyes[0].fov = {-0.95f, 0.7f, 0.8f, -0.85f};
    v.eyes[1].fov = {-0.7f, 0.95f, 0.8f, -0.85f};
    return v;
}

// OpenXR's axes and turns in Unreal's: left is a yaw below zero there, up a pitch above it, and a head tipped to its
// left rolls below zero.
void TestStandingTurns() {
    vr::Pose pose{};
    SetTurn(pose, 1, 30);
    cu::FRotator r = cu::QuatToRotator(headset::Turn(pose.turn));
    CHECK(Near(r.Yaw, -30, 1e-3) && Near(r.Pitch, 0, 1e-3) && Near(r.Roll, 0, 1e-3));
    SetTurn(pose, 0, 20);
    r = cu::QuatToRotator(headset::Turn(pose.turn));
    CHECK(Near(r.Pitch, 20, 1e-3) && Near(r.Yaw, 0, 1e-3) && Near(r.Roll, 0, 1e-3));
    // Tipped to the left, the top of the head points to the left.
    SetTurn(pose, 2, 15);
    const cu::FVector top = cu::QuatRotateVec(headset::Turn(pose.turn), {0, 0, 1});
    CHECK(top.Y < -0.2 && top.Z > 0.9 && Near(top.X, 0, 1e-6));
    CHECK(Is(headset::Offset({0.1f, 0.2f, -0.3f}, 100), {30, 10, 20}));
    CHECK(Is(headset::Offset({0.1f, 0.2f, -0.3f}, 250), {75, 25, 50}));
}

void TestStandingBase() {
    for (const cu::FRotator& clean : {cu::FRotator{0, 70, 0}, cu::FRotator{-40, 70, 0}, cu::FRotator{35, 70, 25}, cu::FRotator{-85, 70, -10}}) {
        const cu::FRotator base = cu::QuatToRotator(headset::Base(clean));
        CHECK(Near(base.Yaw, 70, 1e-2) && Near(base.Pitch, 0, 1e-3) && Near(base.Roll, 0, 1e-3));
    }
}

void TestFreeAim() {
    vr::View v = StandingView();
    v.eyes[1].fov.right = static_cast<float>(50 * std::acos(-1.0) / 180);
    v.turnAt = static_cast<float>(35 * std::acos(-1.0) / 180);
    const auto limits = vr::AimLimitsOf(v);
    const auto initial = headset::Base({0, 30, 0});
    const auto body = headset::Base({35, 75, 0}, limits, initial);
    CHECK(Near(cu::QuatToRotator(body).Yaw, 40, 1e-3));
    const auto held = headset::Base({-25, 27, 0}, limits, body);
    CHECK(Near(cu::QuatToRotator(held).Yaw, 40, 1e-3));
    const auto shot = cu::QuatRotateVec(cu::QuatFromEulerDeg(35, 75, 0), {1, 0, 0});
    for (double look : {0.0, 10.0, 0.0}) {
        SetTurn(v.head, 1, look);
        const auto head = headset::Head(v, body, {}, {});
        const auto turned = cu::QuatToRotator(head.turn);
        CHECK(Near(turned.Yaw, 40 - look, 1e-3) && Near(turned.Pitch, 0, 1e-3));
        vr::AimDepth depth;
        const auto mark = headset::AimMarks({head, head}, {}, shot, 100, 500, depth, 0)[0];
        CHECK(mark.shown && Near(mark.right, std::tan((35 + look) * std::acos(-1.0) / 180), 1e-5) && mark.up > 0);
    }
}

void TestStandingPlaces() {
    vr::View v = StandingView();
    const cu::FVector clean{1000, 2000, 300};
    // Facing along +Y: right is -X.
    const cu::FQuat4d base = headset::Base({-20, 90, 0});
    v.head.at[0] = 0.1f, v.head.at[1] = 0.2f, v.head.at[2] = -0.3f;
    const cu::FVector lean = headset::Lean(v, base, 100);
    CHECK(Is(lean, {-10, 30, 20}));
    headset::Place head = headset::Head(v, base, clean, lean);
    CHECK(Is(head.at, {990, 2030, 320}));
    CHECK(Is(headset::EyeOf(v, 0, head, 100).at, {993.2, 2030, 320}));
    CHECK(Is(headset::EyeOf(v, 1, head, 100).at, {986.8, 2030, 320}));
    CHECK(Is(headset::EyeOf(v, 1, head, 200).at, {983.6, 2030, 320}));
    // Turned left by 90, the head faces +X and its right is +Y.
    SetTurn(v.head, 1, 90);
    head = headset::Head(v, base, clean, {0, 0, 0});
    CHECK(Is(cu::QuatRotateVec(head.turn, {1, 0, 0}), {1, 0, 0}));
    CHECK(Is(headset::EyeOf(v, 1, head, 100).at, {1000, 2003.2, 300}));
    // An eye that is turned out of the head's own direction, as in a headset with canted panels.
    SetTurn(v.eyes[1].fromHead, 1, -10);
    CHECK(Near(cu::QuatToRotator(headset::EyeOf(v, 1, head, 100).turn).Yaw, 10, 1e-2));
}

// A mark laid out by the panel's view is on the straight line from the player's head to what it marks: where that line
// goes through the panel, 2 m from the clean eye and 2.8 m wide.
void TestWorldClock() {
    std::printf("-- frames counted by the world's clock\n");
    headset::WorldClock one, two;
    std::int64_t frame = 0, other = 0;
    CHECK(!one.Stands(12.5f, frame) && frame == 1);
    // The frame's other calls: the other eye, what is laid out after the draw.
    CHECK(one.Stands(12.5f, frame) && one.Stands(12.5f, frame) && frame == 1);
    CHECK(!one.Stands(12.511f, frame) && frame == 2);
    // The other player's first call of the same frame.
    CHECK(!two.Stands(12.511f, other) && other == 1 && one.Stands(12.511f, frame) && frame == 2);
    // Another level.
    CHECK(!one.Stands(0.01f, frame) && frame == 3 && one.Stands(0.01f, frame));
}

void TestHudSight() {
    constexpr double kAspect = 16.0 / 9, kHalfWide = 140, kHalfTall = kHalfWide / kAspect, kAhead = 200;
    const cu::FVector clean{1000, 2000, 300};
    const auto minus = [](const cu::FVector& a, const cu::FVector& b) { return cu::FVector{a.X - b.X, a.Y - b.Y, a.Z - b.Z}; };
    const auto dot = [](const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; };
    const auto scaled = [](const cu::FVector& a, double by) { return cu::FVector{a.X * by, a.Y * by, a.Z * by}; };
    // Facing along +Y: right is -X. The view's own pitch is no part of the panel's place.
    const cu::FQuat4d base = headset::Base({-20, 90, 0});
    struct Panel {
        int axis;
        double deg;
        cu::FVector faces, right, above;  // in the world
    };
    const double half = std::sqrt(0.5);
    for (const Panel& panel : {Panel{1, 0, {0, 1, 0}, {-1, 0, 0}, {0, 0, 1}}, Panel{0, -45, {0, half, -half}, {-1, 0, 0}, {0, half, half}},
                               Panel{1, 90, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}})
        for (const cu::FVector& metres : {cu::FVector{0, 0, 0}, cu::FVector{0.3, 0.1, 0.2}, cu::FVector{-0.2, -0.15, -0.1}}) {
            vr::View v = StandingView();
            SetTurn(v.head, 1, 40);
            v.head.at[0] = static_cast<float>(metres.X), v.head.at[1] = static_cast<float>(metres.Y), v.head.at[2] = static_cast<float>(metres.Z);
            vr::Pose turned{};
            SetTurn(turned, panel.axis, panel.deg);
            const cu::FVector head = headset::Plus(clean, headset::Lean(v, base, 100));
            const headset::HudSight sight = headset::SightOfHud(v, turned.turn, base, head, kAspect);
            const cu::FVector middle = headset::Plus(clean, scaled(panel.faces, kAhead));
            const cu::FVector mark = headset::Plus(headset::Plus(clean, scaled(panel.faces, 1000)), headset::Plus(scaled(panel.right, 100), scaled(panel.above, 50)));
            // As the engine puts it: across by the view's lens, less how far the picture's middle is aside.
            const cu::FVector seen = cu::QuatRotateVec(cu::QuatInv(sight.from.turn), minus(mark, sight.from.at));
            const double x = seen.Y / seen.X / sight.across - sight.aside[0], y = seen.Z / seen.X * kAspect / sight.across - sight.aside[1];
            const cu::FVector line = minus(mark, head);
            const cu::FVector on = minus(headset::Plus(head, scaled(line, dot(minus(middle, head), panel.faces) / dot(line, panel.faces))), middle);
            CHECK(Near(x, dot(on, panel.right) / kHalfWide, 1e-5) && Near(y, dot(on, panel.above) / kHalfTall, 1e-5));
        }
}

// A head that is said to be higher than it is sees the world from up there, through a panel that has not moved.
void TestHudSightRaised() {
    vr::View v = StandingView();
    v.head.at[0] = 0.3f, v.head.at[1] = -0.1f, v.head.at[2] = 0.2f;
    vr::Pose panel{};
    SetTurn(panel, 1, 20);
    const cu::FQuat4d base = headset::Base({-20, 90, 0});
    const auto sight = [&] { return headset::SightOfHud(v, panel.turn, base, headset::Plus({1000, 2000, 300}, headset::Plus(headset::Rise(v, base, 100), headset::Lean(v, base, 100))), 16.0 / 9); };
    const headset::HudSight low = sight();
    v.head.at[1] += 0.3f, v.raise = 0.3f;
    const headset::HudSight high = sight();
    CHECK(Near(high.from.at.Z - low.from.at.Z, 30, 1e-4) && Near(high.across, low.across, 1e-6));
    CHECK(Near(high.aside[0], low.aside[0], 1e-6) && Near(high.aside[1], low.aside[1], 1e-6));
}

// Asked for before the draw, the panel's view is the one of the frame before, gone along with the clean eye.
void TestHudSightCarried() {
    vr::View v = StandingView();
    v.head.at[0] = 0.3f, v.head.at[1] = -0.1f, v.head.at[2] = 0.2f;
    vr::Pose panel{};
    SetTurn(panel, 0, -45);
    std::copy(std::begin(panel.turn), std::end(panel.turn), v.panel);
    const auto sight = [&](const cu::FVector& clean, const cu::FQuat4d& base) {
        return headset::SightOfHud(v, v.panel, base, headset::Plus(clean, headset::Lean(v, base, 100)), 16.0 / 9).from;
    };
    const cu::FVector was{1000, 2000, 300}, now{1040, 1990, 320};
    const cu::FQuat4d base = headset::Base({-20, 90, 0}), turned = headset::Base({10, 130, 0});
    const headset::Place got = headset::Carried(sight(was, base), {was, base}, {now, turned}), want = sight(now, turned);
    CHECK(Near(got.at.X, want.at.X, 1e-6) && Near(got.at.Y, want.at.Y, 1e-6) && Near(got.at.Z, want.at.Z, 1e-6));
    CHECK(Near(std::fabs(got.turn.X * want.turn.X + got.turn.Y * want.turn.Y + got.turn.Z * want.turn.Z + got.turn.W * want.turn.W), 1, 1e-9));
}

// After the draw a mark goes on the panel of the picture that was drawn, and before the next draw on the one that comes.
void TestHudSights() {
    vr::View v = StandingView();
    v.head.at[0] = 0.3f, v.head.at[1] = -0.1f, v.head.at[2] = 0.2f;
    vr::Pose before{}, own{};
    SetTurn(before, 0, -45);
    SetTurn(own, 1, 60);
    const auto sight = [&](const vr::Pose& panel, const headset::Place& eye) {
        return headset::SightOfHud(v, panel.turn, eye.turn, headset::Plus(eye.at, headset::Lean(v, eye.turn, 100)), 16.0 / 9);
    };
    const auto same = [](const headset::HudSight& a, const headset::HudSight& b) {
        const cu::FQuat4d &p = a.from.turn, &q = b.from.turn;
        return Near(a.from.at.X, b.from.at.X, 1e-6) && Near(a.from.at.Y, b.from.at.Y, 1e-6) && Near(a.from.at.Z, b.from.at.Z, 1e-6) &&
               Near(std::fabs(p.X * q.X + p.Y * q.Y + p.Z * q.Z + p.W * q.W), 1, 1e-9) && Near(a.across, b.across, 1e-9) &&
               Near(a.aside[0], b.aside[0], 1e-9) && Near(a.aside[1], b.aside[1], 1e-9);
    };
    const headset::Place was{{1000, 2000, 300}, headset::Base({-20, 90, 0})}, now{{1040, 1990, 320}, headset::Base({10, 130, 0})};
    const headset::HudSights sights{sight(before, was), sight(own, was), was, 7};
    // The clean eye it is asked for has gone on in both.
    CHECK(same(sights.In(7, now), sight(before, was)) && !same(sights.In(7, now), sight(own, was)));
    CHECK(same(sights.In(8, now), sight(own, now)) && !same(sights.In(8, now), sight(before, now)));
    // One painted from the next frame on goes where the panel is by then.
    CHECK(same(sights.In(7, now, true), sight(own, was)) && same(sights.In(8, now, true), sight(own, now)));
}

// The app's side of a View, for this process.
class App {
public:
    App() {
        const std::wstring name = L"Local\\HeadStart.View." + std::to_wstring(GetCurrentProcessId());
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(vr::ViewBlock), name.c_str());
        at_ = static_cast<vr::ViewBlock*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, 0));
    }
    ~App() {
        UnmapViewOfFile(at_);
        CloseHandle(mapping_);
    }
    void Write(std::uint32_t flags, std::uint64_t id) {
        at_->magic = vr::ViewBlock::kMagic, at_->version = vr::ViewBlock::kVersion;
        at_->flags = flags, at_->id = id;
        at_->sequence += 2;
    }

private:
    HANDLE mapping_;
    vr::ViewBlock* at_;
};

// A game may lay the HUD out before the frame begins, when the newest View it can go by is that of the frame before.
void TestHudsView() {
    App app;
    headset::Headset headset;
    app.Write(1, 0);
    // Whether it is written still, or was left behind, shows at its next change.
    CHECK(!headset.Begin(true) && !headset.OfHud());
    const auto begins = [&](std::uint64_t id) {
        app.Write(1, id);
        return headset.Begin(true);
    };
    CHECK(begins(0) && !headset.Now() && !headset.OfHud());
    CHECK(begins(5) && headset.Now()->id == 5 && headset.OfHud()->id == 5);
    CHECK(begins(6) && headset.Now()->id == 6 && headset.OfHud()->id == 5);
    app.Write(1, 7);
    CHECK(headset.Look(true) && headset.Now()->id == 7 && headset.OfHud()->id == 5);
    CHECK(begins(8) && headset.Now()->id == 8 && headset.OfHud()->id == 7);
    // VR was down in between, and the View from before is not one the app knows any more.
    app.Write(0, 9);
    CHECK(!headset.Begin(true));
    CHECK(begins(10) && headset.OfHud()->id == 10);
}

// The character's head goes by the pose, and turned by it as the tracker's is, it faces where the player looks.
void TestHeadOff() {
    const cu::FRotator clean{-10, 170, 0};
    for (const cu::FRotator& turned : {cu::FRotator{25, -160, 12}, cu::FRotator{-40, 100, -20}, cu::FRotator{-10, 170, 0}}) {
        const pose::HeadPose p = headset::HeadOff(turned, clean);
        CHECK(std::fabs(p.yaw) <= 180 && p.x == 0 && p.y == 0 && p.z == 0);
        const Rot r = pose::ApplyRotation({clean.Pitch, clean.Yaw, clean.Roll}, p, true);
        CHECK(Near(r.pitch, turned.Pitch, 1e-3) && Near(std::remainder(r.yaw - turned.Yaw, 360), 0, 1e-3) && Near(r.roll, turned.Roll, 1e-3));
    }
    CHECK(headset::HeadOff({-10, -170, 0}, clean).yaw == 20 && headset::HeadOff({5, 170, 0}, clean).pitch == 15);
}

// What lies on an edge of the eye's angles comes out on that edge of the picture.
template <class T>
void CheckLens(const vr::Fov& fov) {
    // The engine's own, reversed Z with the near plane at 10.
    std::array<T, 16> m{};
    m[0] = T(1), m[5] = T(1.7777), m[11] = T(1), m[14] = T(10);
    std::array<std::uint8_t, 16 + sizeof m + 24> bytes;
    bytes.fill(0xCD);
    std::memcpy(bytes.data() + 16, m.data(), sizeof m);
    CHECK(headset::SetLens<T>(bytes, headset::LensOf(fov)) == 1);
    std::array<T, 16> out;
    std::memcpy(out.data(), bytes.data() + 16, sizeof out);
    const auto across = [&](double tan) { return tan * out[0] + out[8]; };
    const auto up = [&](double tan) { return tan * out[5] + out[9]; };
    CHECK(Near(across(std::tan(fov.left)), -1, 1e-5) && Near(across(std::tan(fov.right)), 1, 1e-5));
    CHECK(Near(up(std::tan(fov.down)), -1, 1e-5) && Near(up(std::tan(fov.up)), 1, 1e-5));
    CHECK(out[10] == 0 && out[11] == 1 && out[14] == 10 && out[15] == 0);
    CHECK(std::all_of(bytes.begin(), bytes.begin() + 16, [](std::uint8_t b) { return b == 0xCD; }) &&
          std::all_of(bytes.end() - 24, bytes.end(), [](std::uint8_t b) { return b == 0xCD; }));
    // An orthographic one, as a map is drawn by, and memory that holds none.
    std::array<T, 16> flat{};
    flat[0] = flat[5] = flat[10] = T(0.001), flat[15] = T(1);
    std::memcpy(bytes.data() + 16, flat.data(), sizeof flat);
    CHECK(headset::SetLens<T>(bytes, headset::LensOf(fov)) == 0);
}

void TestStandingLens() {
    const vr::View v = StandingView();
    for (const vr::Eye& eye : v.eyes) {
        CheckLens<float>(eye.fov);
        CheckLens<double>(eye.fov);
    }
    std::array<std::uint8_t, 8> few{};
    CHECK(headset::SetLens<double>(few, headset::LensOf(v.eyes[0].fov)) == 0);
    // The widest of the four edges, 0.95 radians, to both sides.
    CHECK(Near(headset::HoldingFovDeg(v), 2 * 0.95 * 180 / 3.14159265358979323846, 1e-3));
    CHECK(Near(headset::HalfWidth(v.eyes[0].fov), (std::tan(0.95) + std::tan(0.7)) / 2, 1e-5));
}

// What an engine makes of `T`s for a view from `eye`, its planes and the same four at a time.
template <class T>
std::vector<std::uint8_t> SceneViewWith(std::size_t at, const cu::FVector& eye, const cu::FRotator& facing, double halfAcross, int count) {
    using Volume = headset::ConvexVolume<T>;
    std::vector<std::uint8_t> bytes(at + Volume::kEnd + 0x40, 0);
    const std::int32_t fours = (count + 3) / 4 * 4;
    std::memcpy(bytes.data() + at + 6 * Volume::kPlane + 16, &count, 4);
    std::memcpy(bytes.data() + at + Volume::kFours + 8 * Volume::kPlane + 16, &fours, 4);
    const cu::FQuat4d turn = cu::QuatFromEulerDeg(facing.Pitch, facing.Yaw, facing.Roll);
    const double s = std::sin(halfAcross), c = std::cos(halfAcross);
    const cu::FVector out[] = {{-s, -c, 0}, {-s, c, 0}, {-s, 0, c}, {-s, 0, -c}, {1, 0, 0}, {-1, 0, 0}};
    for (int i = 0; i < count; ++i) {
        const cu::FVector n = cu::QuatRotateVec(turn, out[i]);
        const T plane[] = {T(n.X), T(n.Y), T(n.Z), T(headset::Dot(n, eye) + (i == 4 ? 90000 : i == 5 ? -10 : 0))};
        std::memcpy(bytes.data() + at + i * Volume::kPlane, plane, sizeof plane);
    }
    return bytes;
}

// Whether a ball there is in the volume at `at`, as the engine asks it: by the planes, and by four of them at a time.
template <class T>
std::array<bool, 2> Holds(const std::vector<std::uint8_t>& view, std::size_t at, const cu::FVector& p, double radius) {
    using Volume = headset::ConvexVolume<T>;
    std::int32_t count, fours;
    std::memcpy(&count, view.data() + at + 6 * Volume::kPlane + 16, 4);
    std::memcpy(&fours, view.data() + at + Volume::kFours + 8 * Volume::kPlane + 16, 4);
    std::array<bool, 2> in{true, true};
    const auto real = [&](std::size_t offset) {
        T v;
        std::memcpy(&v, view.data() + at + offset, sizeof v);
        return static_cast<double>(v);
    };
    for (int i = 0; i < count; ++i) {
        const std::size_t o = i * Volume::kPlane, r = sizeof(T);
        in[0] = in[0] && real(o) * p.X + real(o + r) * p.Y + real(o + 2 * r) * p.Z - real(o + 3 * r) <= radius;
    }
    for (int i = 0; i < fours; ++i) {
        const std::size_t o = Volume::kFours + (i / 4 * 16 + i % 4) * sizeof(T), r = 4 * sizeof(T);
        in[1] = in[1] && real(o) * p.X + real(o + r) * p.Y + real(o + 2 * r) * p.Z - real(o + 3 * r) <= radius;
    }
    return in;
}

// ABZU leaves out fish and plants by the frustum of a view it asks for itself, which has the clean camera's.
template <class T>
void CheckSeenVolume(int count) {
    const vr::View v = StandingView();
    const cu::FVector clean{12000, -8000, 3000};
    const cu::FRotator facing{5, 70, 0};
    const cu::FVector ahead = cu::QuatRotateVec(cu::QuatFromEulerDeg(facing.Pitch, facing.Yaw, facing.Roll), {1, 0, 0});
    constexpr std::size_t kAt = 0x600;
    for (const cu::FRotator& turn : {cu::FRotator{0, 0, 0}, cu::FRotator{0, 60, 0}, cu::FRotator{0, -60, 0}, cu::FRotator{45, 0, 0}, cu::FRotator{-45, 0, 0}, cu::FRotator{0, 110, 20}}) {
        const headset::Place head{clean, cu::QuatMul(headset::Base(facing), cu::QuatFromEulerDeg(turn.Pitch, turn.Yaw, turn.Roll))};
        const std::array eyes{headset::EyeOf(v, 0, head, 100), headset::EyeOf(v, 1, head, 100)};
        std::vector<std::uint8_t> view = SceneViewWith<T>(kAt, clean, facing, 0.6, count);
        CHECK(headset::PutSeen<T>(view, clean, ahead, headset::SeenBy(v, eyes)) == kAt);
        for (std::size_t i = 0; i < 2; ++i) {
            const vr::Edges e = headset::EdgesOf(v.eyes[i].fov);
            for (const double away : {50.0, 3000.0, 30000.0})
                for (const float aside : {e.left, 0.0f, e.right})
                    for (const float up : {e.down, 0.0f, e.up}) {
                        const cu::FVector at = headset::Plus(eyes[i].at, cu::QuatRotateVec(eyes[i].turn, {away, away * aside, away * up}));
                        CHECK((Holds<T>(view, kAt, at, 0) == std::array{true, true}));
                    }
        }
        const cu::FVector behind = headset::Plus(clean, cu::QuatRotateVec(head.turn, {-5000, 0, 0}));
        CHECK((Holds<T>(view, kAt, behind, 100) == std::array{false, false}));
        // The plane beyond which the game draws nothing is where it was, and only a game that has one leaves out by it.
        const cu::FVector beyond = headset::Plus(clean, cu::QuatRotateVec(headset::Base(facing), {100000, 0, 0}));
        const auto seen = SceneViewWith<T>(kAt, clean, facing, 0.6, count);
        const bool holds = count == 4 && (turn.Yaw == 0 && turn.Pitch == 0);
        CHECK(Holds<T>(seen, kAt, beyond, 0)[0] == (count == 4));
        if (count > 4 || holds) CHECK((Holds<T>(view, kAt, beyond, 0) == std::array{holds, holds}));
    }
    // One of another view's is left alone, and so is one that has its planes elsewhere.
    std::vector<std::uint8_t> other = SceneViewWith<T>(kAt, {0, 0, 0}, facing, 0.6, count);
    const std::vector<std::uint8_t> was = other;
    const headset::Place still{clean, headset::Base(facing)};
    CHECK(!headset::PutSeen<T>(other, clean, ahead, headset::SeenBy(v, {still, still})) && other == was);
    std::vector<std::uint8_t> elsewhere = SceneViewWith<T>(kAt, clean, facing, 0.6, count);
    elsewhere[kAt + 6 * headset::ConvexVolume<T>::kPlane] = 1;
    CHECK(!headset::PutSeen<T>(elsewhere, clean, ahead, headset::SeenBy(v, {still, still})));
    // In the game the memory may end before the span that is looked through does, and nothing but the frustum is written:
    // here the game changes a byte elsewhere in the view while it is read.
    const auto planes = headset::SeenBy(v, {still, still});
    std::vector<std::uint8_t> live = SceneViewWith<T>(kAt, clean, facing, 0.6, count);
    live.resize((kAt + headset::ConvexVolume<T>::kEnd + 0xff) / 0x100 * 0x100);
    std::vector<std::uint8_t> expected = live;
    CHECK(headset::PutSeen<T>(expected, clean, ahead, planes) == kAt);
    expected[0x10] = 77;
    const auto start = reinterpret_cast<std::uintptr_t>(live.data());
    const auto readTo = [&](std::size_t readable) {
        return [&live, start, readable](std::uintptr_t from, void* to, std::size_t bytes) {
            if (from + bytes > start + readable) return false;
            std::memcpy(to, reinterpret_cast<const void*>(from), bytes);
            live[0x10] = 77;
            return true;
        };
    };
    CHECK(!headset::PutSeenAt<T>(start, 0x1800, readTo(kAt + 0x100), clean, ahead, planes));
    CHECK(headset::PutSeenAt<T>(start, 0x1800, readTo(live.size()), clean, ahead, planes) == kAt && live == expected);
}

using CountFn = int(__fastcall*)(int);
CountFn g_past = nullptr;
int __fastcall CountOurs(int n) { return g_past(n) + 100; }

// Hogwarts Legacy, 2026-12-28: MinHook had found memory near CalcSceneView in one start and none in the next, and 3D stayed off.
void TestDetourWithNoMemoryNear() {
    std::printf("-- a detour on a function with no free memory near it\n");
    constexpr std::size_t kAround = 0x50000000, kPage = 0x1000;
    auto* const all = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 2 * kAround, MEM_RESERVE, PAGE_NOACCESS));
    CHECK(all != nullptr);
    if (!all) return;
    auto* const code = static_cast<std::uint8_t*>(VirtualAlloc(all + kAround, kPage, MEM_COMMIT, PAGE_READWRITE));
    CHECK(code != nullptr);
    if (!code) return;
    // push rbx, push rbp, push r12; sub rsp, 20h; nop; mov r11d, 2, which byte 14 is inside; lea eax, [rcx+1]; add rsp, 20h; pops; ret
    constexpr std::uint8_t kCounts[] = {0x40, 0x53, 0x55, 0x41, 0x54, 0x48, 0x83, 0xEC, 0x20, 0x90, 0x41, 0xBB, 0x02, 0, 0, 0,
                                        0x8D, 0x41, 0x01, 0x48, 0x83, 0xC4, 0x20, 0x41, 0x5C, 0x5D, 0x5B, 0xC3};
    // cmp byte ptr [rip+0], 0 and what follows: it reads by where it stands.
    constexpr std::uint8_t kByPlace[] = {0x40, 0x53, 0x80, 0x3D, 0, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x5B, 0xC3};
    // xor eax, eax; ret, and another function right behind it.
    constexpr std::uint8_t kShort[] = {0x33, 0xC0, 0xC3, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    std::memcpy(code, kCounts, sizeof kCounts);
    std::memcpy(code + 0x40, kByPlace, sizeof kByPlace);
    std::memcpy(code + 0x80, kShort, sizeof kShort);
    // Jumps back to its second byte at the end, and the module says where that is.
    std::uint8_t loops[] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0xEB, 0xF0, 0xC3};
    std::memcpy(code + 0xC0, loops, sizeof loops);
    std::memcpy(code + 0x101, kCounts, sizeof kCounts);
    static RUNTIME_FUNCTION table[] = {{0xC0, 0xC0 + sizeof loops, 0x200}};
    CHECK(RtlAddFunctionTable(table, 1, reinterpret_cast<DWORD64>(code)) != 0);
    DWORD old = 0;
    CHECK(VirtualProtect(code, kPage, PAGE_EXECUTE_READ, &old) != 0);
    const auto count = reinterpret_cast<CountFn>(code);
    const auto at = reinterpret_cast<std::uintptr_t>(code);
    const std::uintptr_t past = eyes::DetourInPlace(at, reinterpret_cast<void*>(&CountOurs), 0, "Count");
    g_past = reinterpret_cast<CountFn>(past);
    CHECK(count(1) == 2);
    CHECK(eyes::SwitchInPlace(at, true, "Count").empty());
    CHECK(count(1) == 102);
    CHECK(g_past(1) == 2);
    CHECK(eyes::DetourInPlace(at, reinterpret_cast<void*>(&CountOurs), past, "Count") == past);
    CHECK(eyes::SwitchInPlace(at, false, "Count").empty());
    CHECK(count(1) == 2 && std::memcmp(code, kCounts, sizeof kCounts) == 0);
    CHECK(eyes::SwitchInPlace(at, true, "Count").empty() && count(1) == 102);
    CHECK(eyes::SwitchInPlace(at, false, "Count").empty());
    for (const std::size_t other : {0x40, 0x80, 0xC0, 0x101}) {
        std::string why;
        try {
            eyes::DetourInPlace(at + other, reinterpret_cast<void*>(&CountOurs), 0, "Other");
        } catch (const std::exception& e) {
            why = e.what();
        }
        CHECK(why == "no detour on Other: no memory near it, and its first 14 bytes cannot be moved");
    }
}

// The game's viewport is copied whole with the word its object begins by, which may be the first of the memory there is.
void TestCopyAround() {
    std::printf("-- a copy of an object and what lies before it\n");
    constexpr std::uintptr_t kAt = 0x10000;
    struct Part : cameraunlock::memory::Memory {
        std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(0x800);
        bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
            if (addr < kAt || addr + size > kAt + bytes.size()) return false;
            std::memcpy(out, bytes.data() + (addr - kAt), size);
            return true;
        }
    } mem;
    for (std::size_t i = 0; i < mem.bytes.size(); ++i) mem.bytes[i] = static_cast<std::uint8_t>(i * 7 + 1);
    const auto copy = [&](std::uintptr_t from, std::array<std::uint8_t, 16>& before, std::vector<std::uint8_t>& bytes) {
        before.fill(0xcc);
        return uht::eyes::CopyAround(mem, from, before, bytes, 0x200);
    };
    std::array<std::uint8_t, 16> before;
    std::vector<std::uint8_t> bytes(0x400);
    const auto is = [&](std::size_t at, std::size_t many) { return std::equal(bytes.begin(), bytes.begin() + many, mem.bytes.begin() + at); };
    CHECK(copy(kAt + 16, before, bytes) == 0x400 && is(16, 0x400) && std::equal(before.begin(), before.end(), mem.bytes.begin()));
    // The object begins with the memory: its first word is there, and the one before that is nothing.
    CHECK(copy(kAt + 8, before, bytes) == 0x400 && is(8, 0x400));
    CHECK(std::all_of(before.begin(), before.begin() + 8, [](std::uint8_t b) { return b == 0; }) && std::equal(before.begin() + 8, before.end(), mem.bytes.begin()));
    // The memory ends soon after it, and too soon.
    CHECK(copy(kAt + 0x500, before, bytes) == 0x200 && is(0x500, 0x200));
    CHECK(copy(kAt + 0x700, before, bytes) == 0);
}

// Which calls for a view are the frame's own, which the engine's alone, and which are shown to what puts the eyes' frustum in.
void TestWorkOut() {
    std::printf("-- whose a view is\n");
    const auto by = [](const headset::Asked& asked, void* view) {
        uht::eyes::FrameViews views(true);
        std::string said;
        void* const got = headset::WorkOut(views, asked, [&] { said += "engine "; return view; },
                                           [&](void* v) { said += v == view ? "own " : "another "; }, [&] { said += "frame "; return view; });
        CHECK(got == view);
        return said;
    };
    int view = 0;
    CHECK(by({true, true, true, false}, &view) == "frame ");
    CHECK(by({true, true, true, true}, &view) == "frame ");
    // The game's, between frames, of the player who stands inside.
    CHECK(by({false, true, false, true}, &view) == "engine own ");
    CHECK(by({false, true, true, true}, &view) == "engine own ");
    CHECK(by({false, true, false, true}, nullptr) == "engine ");
    // Another player's, one from another thread or with no headset on, and those inside Draw that are not the eyes'.
    CHECK(by({false, false, false, true}, &view) == "engine ");
    CHECK(by({false, true, false, false}, &view) == "engine ");
    CHECK(by({true, true, false, true}, &view) == "engine ");
    CHECK(by({true, false, true, true}, &view) == "engine ");
}

void TestAbzuStroke() {
    std::printf("-- ABZU's strokes by the view\n");
    using namespace uht;
    namespace cu = ::cameraunlock::unreal;
    const auto along = [](const cu::FQuat4d& q) { return cu::QuatRotateVec(q, {1, 0, 0}); };
    const auto same = [](const cu::FVector& a, const cu::FVector& b) {
        return std::hypot(a.X - b.X, a.Y - b.Y, a.Z - b.Z) < 1e-6;
    };
    // Looking 30 degrees up along yaw 90: Unreal's right of that is -X.
    const cu::FQuat4d view = cu::QuatFromEulerDeg(30, 90, 0);
    const double c = std::cos(30 * steering::kDegToRad), h = 0.5;
    abzu::Stroke stroke;
    CHECK(same(along(stroke.Heading(view, 0, 1, 0)), {0, c, h}));
    CHECK(stroke.Share() == 1);
    CHECK(same(along(stroke.Heading(view, 0, -1, 0)), {0, -c, -h}));
    CHECK(same(along(stroke.Heading(view, 1, 0, 0)), {-1, 0, 0}));
    CHECK(same(along(stroke.Heading(view, -1, 0, 0)), {1, 0, 0}));
    CHECK(same(along(stroke.Heading(view, -1, 1, 0)), {std::sqrt(0.5), c * std::sqrt(0.5), h * std::sqrt(0.5)}));
    CHECK(stroke.Share() == 1);
    CHECK(same(along(stroke.Heading(view, 0.3, 0.4, 0)), {-0.6, 0.8 * c, 0.8 * h}));
    CHECK(std::fabs(stroke.Share() - 0.5) < 1e-9);
    // Gliding on with the keys let go, the diver keeps the way it went whichever way the view turns, until it drifts.
    stroke.Heading(view, 1, 0, 300);
    const cu::FQuat4d turned = cu::QuatFromEulerDeg(0, 0, 0);
    CHECK(same(along(stroke.Heading(turned, 0, 0, 300)), {-1, 0, 0}));
    CHECK(stroke.Share() == 0);
    CHECK(same(along(stroke.Heading(turned, 0, 0, 50)), {1, 0, 0}));
    // Back from the game's hands there is no stroke to keep.
    stroke.Heading(view, 1, 0, 300);
    stroke.LetGo();
    CHECK(same(along(stroke.Heading(turned, 0, 0, 300)), {1, 0, 0}));

    // The body comes round to the view, further in a longer step, never past it, and two halves of a step are the step.
    const cu::FQuat4d from = cu::QuatFromEulerDeg(0, 0, 0), to = cu::QuatFromEulerDeg(0, 60, 0);
    const auto yaw = [](const cu::FQuat4d& q) { return cu::QuatToRotator(q).Yaw; };
    CHECK(std::fabs(yaw(abzu::TurnedTo(from, to, 0))) < 1e-9);
    const double once = yaw(abzu::TurnedTo(from, to, 0.02));
    CHECK(once > 5 && once < 30);
    CHECK(std::fabs(yaw(abzu::TurnedTo(abzu::TurnedTo(from, to, 0.01), to, 0.01)) - once) < 1e-6);
    CHECK(std::fabs(yaw(abzu::TurnedTo(from, to, 1.0)) - 60) < 0.01);

    // A somersault past straight up does not come round, a turn does, and so does a turn made while leaning over.
    const auto at = [](double pitch, double yaw2, double roll) { return cu::QuatFromEulerDeg(pitch, yaw2, roll); };
    CHECK(std::fabs(abzu::CameRound(at(80, 30, 0), cu::QuatMul(at(80, 30, 0), at(20, 0, 0)))) < 1e-9);
    CHECK(std::fabs(abzu::CameRound(at(0, 175, 0), at(0, -175, 0)) - 10) < 1e-9);
    CHECK(std::fabs(abzu::CameRound(at(40, 0, 25), cu::QuatMul(at(0, 12, 0), at(40, 0, 25))) - 12) < 1e-9);

    // movss xmm0, [rdi + 0x284]; movss xmm1, [rbx + 0x288]; and a constant that is no field.
    const std::vector<std::uint8_t> code{0xf3, 0x0f, 0x10, 0x87, 0x84, 0x02, 0, 0, 0xf3, 0x0f, 0x10, 0x8b,
                                         0x88, 0x02, 0,    0,    0xb8, 0x94, 0x02, 0, 0};
    CHECK(abzu::Reaches(code, {0x284, 0x288}));
    CHECK(!abzu::Reaches(code, {0x284, 0x28c}));
}

// The way ABZU's view faces, over what takes it away and what turns the diver.
void TestAbzuLook() {
    std::printf("-- the way ABZU's view faces\n");
    using namespace uht;
    namespace cu = ::cameraunlock::unreal;
    const auto body = [](double yaw) { return cu::QuatFromEulerDeg(0, yaw, 0); };
    const auto is = [](const abzu::Look& l, double pitch, double yaw) { return std::fabs(l.Pitch() - pitch) < 1e-6 && std::fabs(l.Yaw() - yaw) < 1e-6; };
    abzu::Look look;
    CHECK(!look.Start(true, {10, 40, 0}, body(40)) && is(look, 10, 40));
    look.Turn(30, 20);
    look.Follow(false, body(65));
    CHECK(is(look, 30, 70));
    // Cut away from by a gate, and the body turned 45 degrees meanwhile.
    look.LetGo(false);
    CHECK(look.Start(true, {0, 110, 0}, body(110)) && is(look, 30, 115));
    // The camera flew out, and flies in to the way the diver now faces.
    look.LetGo(true);
    CHECK(!look.Start(true, {5, 44.7, 0}, body(44.7)) && is(look, 5, 44.7));
    // First it was cut away from, and then switched off.
    look.LetGo(false);
    look.LetGo(true);
    CHECK(!look.Start(true, {0, 10, 0}, body(10)) && is(look, 0, 10));
    // Another diver.
    look.LetGo(false);
    CHECK(!look.Start(false, {0, -80, 0}, body(-80)) && is(look, 0, -80));
    // The game's turns take the view along, those of the view's own do not.
    look.Follow(true, body(-60));
    CHECK(is(look, 0, -60));
    look.Follow(false, body(-20));
    look.Follow(true, body(-10));
    CHECK(is(look, 0, -50));
    // Walking to the side when a climb begins: the game's own heading first, and then the turns of the climb.
    look.Follow(false, body(-50));
    look.Stepped(true);
    look.PutBack(body(-140));
    look.Follow(true, body(-140));
    CHECK(is(look, 0, -50));
    look.Follow(true, body(-130));
    CHECK(is(look, 0, -40));
    // Only the first of the game's steps does that. Out of the pocket and swimming, none does: a script that takes the
    // diver then turns the view with it.
    look.PutBack(body(-170));
    look.Follow(true, body(-140));
    CHECK(is(look, 0, -50));
    look.Stepped(true);
    look.Stepped(false);
    look.PutBack(body(-170));
    look.Follow(true, body(-130));
    CHECK(is(look, 0, -40));
    // Put back while a gate holds the view, which comes back as it was; and nothing of it is kept for another diver.
    look.Stepped(true);
    look.LetGo(false);
    look.PutBack(body(20));
    CHECK(look.Start(true, {0, 20, 0}, body(20)) && is(look, 0, -40));
    look.Stepped(true);
    look.LetGo(false);
    CHECK(!look.Start(false, {0, -40, 0}, body(-40)) && !look.Faces() && is(look, 0, -40));
    look.Turn(-10, 0);
    look.Turn(-170, 200);
    CHECK(is(look, 80, 140));
    look.Turn(0, -200);
    CHECK(is(look, -80, 140));
    CHECK(!look.Start(false, {-88, 0, 0}, body(0)) && is(look, -80, 0));

    const auto turned = [](bool x, bool y) { return abzu::TurnedBy({3, 2}, x, y); };
    CHECK(turned(false, true).right == 3 && turned(false, true).up == 2);
    CHECK(turned(true, true).right == -3 && turned(true, false).up == -2);
    // The mouse and the stick pushed away both look up as the game comes, and both down with the option the other way.
    CHECK(abzu::LookedBy({0, 2}, {}, false, true).up == 2 && abzu::LookedBy({}, {0, -2}, false, true).up == 2);
    CHECK(abzu::LookedBy({0, 2}, {}, false, false).up == -2 && abzu::LookedBy({}, {0, -2}, false, false).up == -2);
    CHECK(abzu::LookedBy({3, 0}, {1, 0}, false, true).right == 4);

    abzu::BodyCheck check;
    CHECK(!check.Passed() && !check.Broken());
    for (int i = 1; i < abzu::BodyCheck::kFailures; ++i) check.Seen(false, true);
    CHECK(!check.Passed() && !check.Broken());
    check.Seen(true, true);
    CHECK(check.Passed());
    for (int i = 1; i < abzu::BodyCheck::kFailures; ++i) check.Seen(false, true);
    CHECK(!check.Passed() && !check.Broken());
    check.Seen(false, true);
    CHECK(check.Broken());
    // Another mode may keep the body elsewhere; there it is not steered, and nothing is given up.
    abzu::BodyCheck afloat;
    for (int i = 0; i < 2 * abzu::BodyCheck::kFailures; ++i) afloat.Seen(false, false);
    CHECK(!afloat.Passed() && !afloat.Broken());
}

// One of the game's own steps, run by the view.
void TestAbzuStep() {
    std::printf("-- ABZU's step by the view\n");
    using namespace uht;
    namespace cu = ::cameraunlock::unreal;
    abzu::Before before{};
    before.pitch = 0.5f, before.yaw = -1;
    const auto keys = [&](bool x, bool y, float button) { return abzu::KeysOf(before, x, y, button); };
    CHECK(keys(false, false, 0).right == -1 && keys(true, false, 0).right == 1);
    CHECK(keys(false, false, 0).ahead == 0.5 && keys(false, true, 0).ahead == -0.5);
    // The button swims ahead, no further than the keys can, and what is no button is not taken for one.
    CHECK(keys(false, false, 1).ahead == 1 && keys(false, true, 1).ahead == 0.5);
    CHECK(keys(false, false, 1e20f).ahead == 0.5 && keys(false, false, -3).ahead == 0.5);

    const cu::FQuat4d view = cu::QuatFromEulerDeg(0, 90, 0), was = cu::QuatFromEulerDeg(0, 60, 0);
    const auto yaw = [](const abzu::Body& b) { return cu::QuatToRotator(abzu::TurnOf(b)).Yaw; };
    abzu::Body body{};
    abzu::Turn(body, was);
    body.spin = before.body.spin = {1, 2, 3};
    abzu::Turn(before.body, was);
    abzu::Stroke stroke;
    float swim = 0.25f;
    int steps = 0;
    abzu::Swim(body, before, stroke, view, {1, 0}, swim, 0.02, [&] {
        ++steps;
        // To the view's right, which is yaw 180, with nothing left for the game to turn it by.
        CHECK(std::fabs(std::fabs(yaw(body)) - 180) < 1e-3 && std::fabs(std::fabs(yaw(before.body)) - 180) < 1e-3);
        CHECK(body.spin.X == 0 && before.body.spin.Z == 0 && before.pitch == 0 && before.yaw == 0);
        body.velocity = {-300, 0, 0};
    });
    CHECK(steps == 1 && swim == 1 && body.velocity.X == -300);
    // Then the body is its own again, a little nearer to the view, and the game sees no spin in it.
    CHECK(yaw(body) > 60 && yaw(body) < 90 && std::fabs(yaw(before.body) - 60) < 1e-3);
    // No key, and the button is left as the game eases it.
    swim = 0.1f;
    abzu::Swim(body, before, stroke, view, {0, 0}, swim, 0.02, [] {});
    CHECK(swim == 0.1f);

    // Who has the diver. In a mode that is not steered, and none of whose steps was found, the game has.
    using abzu::Moves;
    const abzu::Modes modes{1, 2, 3, 5}, waterOnly{1, 0, 0, 0};
    CHECK(abzu::MovesIn(1, modes, false, 0) == Moves::Swum && abzu::MovesIn(2, modes, false, 0) == Moves::SwumLevel);
    CHECK(abzu::MovesIn(3, modes, false, 0) == Moves::Walked && abzu::MovesIn(5, modes, false, 0) == Moves::Walked);
    CHECK(abzu::MovesIn(4, modes, false, 0) == Moves::ByGame);
    // Climbing out and tumbling take the view along.
    CHECK(abzu::MovesIn(3, modes, false, 3) == Moves::ByGame && abzu::MovesIn(5, modes, false, 1) == Moves::ByGame);
    CHECK(abzu::MovesIn(1, modes, true, 0) == Moves::ByGame && abzu::MovesIn(3, modes, true, 0) == Moves::ByGame);
    CHECK(abzu::MovesIn(0, waterOnly, false, 0) == Moves::ByGame && abzu::MovesIn(2, waterOnly, false, 0) == Moves::ByGame);

    // Walking to the view's left in an air pocket: the game turns the body that way, and it is drawn facing the view.
    abzu::Turn(body, view);
    bool walks = true;
    // Held back, the game would spin the diver round at any speed above this; it gets its own number back after.
    float quickTurnAbove = 120;
    const auto walk = [&] {
        abzu::Walk(body, 90, 0.02, &quickTurnAbove, [&] {
            CHECK(std::fabs(yaw(body) - 90) < 1e-3);
            CHECK(quickTurnAbove > 1e6f);
            abzu::Turn(body, cu::QuatFromEulerDeg(0, 0, 0));
        }, [&] { return walks; });
    };
    walk();
    CHECK(quickTurnAbove == 120);
    walk();
    CHECK(std::fabs(yaw(body) - 90) < 1e-3);
    // Climbing out, it is as the game has it.
    walks = false;
    walk();
    CHECK(std::fabs(yaw(body)) < 1e-3);
}

// The eye of a body that swims head first into a wall across X at 100, and along it.
void TestWallHold() {
    std::printf("-- an eye held off the walls\n");
    struct Wall {
        double from = 0, at = 100, radius = 10;
        int asked = 0;
    } wall;
    const auto query = [](void* self, const cameraunlock::math::Vec3&, const cameraunlock::math::Vec3& way, float most) {
        auto& w = *static_cast<Wall*>(self);
        ++w.asked;
        const double room = w.at - w.radius - w.from;
        cameraunlock::camera::LeanObstruction o{true, way.x > 0 && way.x * most > room, 0};
        o.distance = static_cast<float>(way.x > 0 ? room / way.x : 0);
        return o;
    };
    // Past the corner of what is drawn, at 74 degrees up and down on a 32:9 screen.
    const double up = std::tan(37 * uht::steering::kDegToRad), side = up * 32 / 9;
    CHECK(uht::lean::EyeRadiusCm(2, 0, 0) == 6 && uht::lean::EyeRadiusCm(2, 74, 32.0 / 9) == 6 && 6 > 2 * std::sqrt(1 + up * up + side * side));
    // A player's own 90 degrees reaches further there, and not on a 16:9 screen; and however wide, 5 times is the most.
    CHECK(uht::lean::EyeRadiusCm(2, 90, 32.0 / 9) > 7.6 && uht::lean::EyeRadiusCm(2, 90, 32.0 / 9) < 7.7);
    CHECK(uht::lean::EyeRadiusCm(2, 90, 16.0 / 9) == 6 && uht::lean::EyeRadiusCm(2, 140, 32.0 / 9) == 10);

    uht::lean::WallHold hold;
    double now = 1000;
    const auto eye = [&](double x, const cu::FVector& offset) {
        wall.from = x;
        now += 16;
        const cu::FVector off = hold.Apply(now, {x, 0, 0}, offset, {1, 0.9f}, query, &wall);
        return cu::FVector{x + off.X, off.Y, off.Z};
    };
    // In the open it is where the head is; against the wall it stops short of it by the sphere and the skin, at once.
    CHECK(std::fabs(eye(0, {60, 0, 0}).X - 60) < 1e-4);
    CHECK(std::fabs(eye(50, {60, 0, 0}).X - 89) < 1e-4);
    CHECK(std::fabs(eye(80, {60, 0, 0}).X - 89) < 1e-4);
    // Turned along the wall it comes back out over some frames, and not past the head.
    const double first = eye(80, {0, 60, 0}).Y;
    CHECK(first > 5 && first < 40);
    double last = first;
    for (int i = 0; i < 200; ++i) {
        const double y = eye(80, {0, 60, 0}).Y;
        CHECK(y >= last - 1e-4 && y <= 60.0001);
        last = y;
    }
    CHECK(std::fabs(last - 60) < 0.1);
    // A cut to elsewhere brings no wall along, nor does a gap.
    eye(80, {60, 0, 0});
    CHECK(std::fabs(eye(-500, {60, 0, 0}).X + 440) < 1e-4);
    eye(80, {60, 0, 0});
    now += 1000;
    CHECK(std::fabs(eye(80, {0, 60, 0}).Y - 60) < 1e-4);
    CHECK(wall.asked > 200);
}

void TestSeenVolume() {
    for (const int count : {4, 5, 6}) {
        CheckSeenVolume<float>(count);
        CheckSeenVolume<double>(count);
    }
    // Only a game whose profile says that it draws by it is given one.
    int from = 0;
    CHECK(headset::SeenFor(true, &from) == &from && headset::SeenFor(false, &from) == nullptr);
}

void TestStandingMark() {
    const headset::Place eye{{100, 200, 300}, cu::QuatFromEulerDeg(0, 90, 0)};
    const vr::Mark mark = headset::MarkAt(eye, {50, 700, 400});
    CHECK(mark.shown && Near(mark.right, 0.1, 1e-5) && Near(mark.up, 0.2, 1e-5));
    CHECK(!headset::MarkAt(eye, {50, -300, 400}).shown && !headset::MarkAt(eye, {100, 200.5, 300}).shown);

    const vr::View view = StandingView();
    for (double scale : {50.0, 100.0, 200.0}) {
        const headset::Place camera{eye.at, headset::Base({35, 70, 0})};
        const std::array eyes{headset::EyeOf(view, 0, camera, scale), headset::EyeOf(view, 1, camera, scale)};
        vr::AimDepth depth;
        const auto aim = [&](double metres) {
            return headset::AimMarks(eyes, camera.at, cu::QuatRotateVec(camera.turn, {1, 0, 0}), scale, scale * metres, depth, 0);
        };
        for (double metres : {100.0, 10.0, 3.0, 1.0, 0.5}) {
            const auto marks = aim(metres);
            CHECK(marks[0].shown && marks[1].shown);
            CHECK(Near(marks[0].right, 0.032 / metres, 1e-5) && Near(marks[1].right, -0.032 / metres, 1e-5));
            CHECK(Near(marks[0].up, 0, 1e-5) && Near(marks[1].up, 0, 1e-5));
        }
        CHECK(Near(aim(0.35)[0].opacity, 0.5, 1e-5));
        CHECK(!aim(0.2)[0].shown && !aim(0.1)[1].shown);
    }
}

void TestStandingReticle() {
    const vr::View view = StandingView();
    const cu::FQuat4d clean = cu::QuatFromEulerDeg(10, 75, 0);
    const cu::FVector ahead = cu::QuatRotateVec(clean, {1, 0, 0}), right = cu::QuatRotateVec(clean, {0, 1, 0}), up = cu::QuatRotateVec(clean, {0, 0, 1});
    constexpr double scale = 50;
    constexpr float reach = 0.2f;
    double wide = 0;
    // However the head is turned and tipped, it is at one place in the world, upright and square to the aim.
    for (const cu::FRotator& turned : {cu::FRotator{0, 75, 0}, cu::FRotator{0, 75, 30}, cu::FRotator{-20, 50, -40}}) {
        const headset::Place head{{100, 200, 300}, cu::QuatFromEulerDeg(turned.Pitch, turned.Yaw, turned.Roll)};
        const std::array eyes{headset::EyeOf(view, 0, head, scale), headset::EyeOf(view, 1, head, scale)};
        for (double metres : {1.0, 2.0, 4.0, 8.0, 12.0, 60.0}) {
            vr::AimDepth depth;
            auto marks = headset::AimMarks(eyes, head.at, ahead, scale, scale * metres, depth, 0);
            headset::LayReticle(marks, eyes, clean, scale, reach);
            for (int i = 0; i < 2; ++i) {
                const auto world = [&](const vr::Vec& v) { return cu::QuatRotateVec(eyes[i].turn, {-v[2], v[0], v[1]}); };
                const auto same = [](const cu::FVector& a, const cu::FVector& b) { return Near(a.X, b.X, 1e-2) && Near(a.Y, b.Y, 1e-2) && Near(a.Z, b.Z, 1e-2); };
                const auto times = [](const cu::FVector& v, double by) { return cu::FVector{v.X * by, v.Y * by, v.Z * by}; };
                const vr::Mark::Reticle& r = marks[i].reticle;
                CHECK(r.shown && same(headset::Plus(eyes[i].at, world(r.middle)), headset::Plus(head.at, times(ahead, metres * scale))));
                wide = std::hypot(r.right[0], r.right[1], r.right[2]);
                CHECK(same(world(r.right), times(right, wide)) && same(world(r.up), times(up, wide)));
                // One size in the world from 2 m to 12 m, and one angle before and beyond.
                CHECK(Near(wide / scale, reach * 4 * metres / std::clamp(metres, 2.0, 12.0), 2e-3));
            }
        }
    }
    std::array<vr::Mark, 2> none{};
    headset::LayReticle(none, {}, clean, scale, reach);
    CHECK(!none[0].reticle.shown && !none[1].reticle.shown);
}

void TestStandingGlass() {
    const vr::View view = StandingView();
    const headset::Place head{{100, 200, 300}, headset::Base({0, 70, 0})};
    const cu::FRotator clean{10, 75, 0};
    const auto turn = [](const cu::FRotator& r) { return cu::QuatFromEulerDeg(r.Pitch, r.Yaw, r.Roll); };
    const cu::FVector ahead = cu::QuatRotateVec(turn(clean), {1, 0, 0});
    const cu::FRotator along = headset::Along(ahead, {10, 75, 5});
    CHECK(Near(along.Pitch, 10, 1e-4) && Near(along.Yaw, 75, 1e-4) && along.Roll == 5);
    const cu::FVector aimed{head.at.X + ahead.X * 3000, head.at.Y + ahead.Y * 3000, head.at.Z + ahead.Z * 3000};
    for (const double scale : {50.0, 100.0}) {
        // However the head is turned, the glass is where it was in the world.
        for (const double yaw : {0.0, 25.0, -60.0}) {
            const headset::Place turned{head.at, turn({-15, 70 + yaw, 8})};
            const std::array eyes{headset::EyeOf(view, 0, turned, scale), headset::EyeOf(view, 1, turned, scale)};
            const auto glass = headset::GlassAt(eyes, head.at, aimed, turn(clean), scale);
            for (std::size_t i = 0; i < 2; ++i) {
                CHECK(glass[i].shown);
                const auto world = [&](const vr::Vec& v) {
                    return cu::QuatRotateVec(eyes[i].turn, {-v[2] * scale, v[0] * scale, v[1] * scale});
                };
                const cu::FVector m = world(glass[i].middle), r = world(glass[i].right), u = world(glass[i].up);
                CHECK(Near(eyes[i].at.X + m.X, head.at.X + ahead.X * scale, 1e-2) && Near(eyes[i].at.Y + m.Y, head.at.Y + ahead.Y * scale, 1e-2) &&
                      Near(eyes[i].at.Z + m.Z, head.at.Z + ahead.Z * scale, 1e-2));
                CHECK(Near(r.Z, 0, 1e-2) && u.Z > 0.9 * std::hypot(u.X, u.Y, u.Z) && Near(std::hypot(r.X, r.Y, r.Z) / scale, std::tan(15 * std::acos(-1.0) / 180), 1e-4));
            }
        }
    }
    CHECK(!headset::GlassAt({head, head}, head.at, head.at, turn(clean), 100)[0].shown);
}

void TestFindSettings() {
    const std::array<headset::Planted, 4> planted{{{0, 0.0123f}, {8, 0.0234f}, {20, 0.0345f}, {24, 0.0456f}}};
    std::vector<std::uint8_t> view(200);
    const auto put = [&](std::size_t from, int many) {
        for (int i = 0; i < many; ++i) std::memcpy(view.data() + from + planted[static_cast<std::size_t>(i)].at, &planted[static_cast<std::size_t>(i)].value, 4);
    };
    CHECK(!headset::FindSettings(view, planted));
    put(100, 2);
    CHECK(!headset::FindSettings(view, planted));
    put(100, 3);
    CHECK(headset::FindSettings(view, planted) == 100u);
    put(40, 4);
    CHECK(headset::FindSettings(view, planted) == 40u);
    // The last place it can be in, and one that would reach past the end.
    std::ranges::fill(view, std::uint8_t{0});
    put(172, 4);
    CHECK(headset::FindSettings(view, planted) == 172u);
    CHECK(!headset::FindSettings(std::span(view).first(196), planted));
}

void TestFlatFor() {
    headset::FlatFor f;
    CHECK(!f.Tell(true, 5000) && !f.Tell(true, 5999) && f.Tell(true, 6000) && f.Tell(true, 9000));
    CHECK(!f.Tell(false, 9010) && !f.Tell(true, 9020) && !f.Tell(true, 10019) && f.Tell(true, 10020));
}

// Which frame a picture is of, on the thread that presents it.
void TestSlotsComing() {
    constexpr std::uint32_t kBuilds = 1, kPresents = 2;
    const auto is = [](const eyes::SlotsComing::Came& came, std::optional<int> slot) { return came.known && came.slot == slot; };
    const auto draw = [&](eyes::SlotsComing& s, int slot) {
        s.Built(slot);
        s.Asked(slot, kBuilds);
    };
    {
        // One thread, with the next frame built meanwhile.
        eyes::SlotsComing s;
        CHECK(!s.InStep());
        s.StartAgain();
        CHECK(s.InStep() && !s.Presents(false, kBuilds).known);
        draw(s, 4);
        s.Built(5);
        CHECK(is(s.Presents(true, kBuilds), 4) && s.InStep());
        // The renderer never came to 5 (its scene was drawn elsewhere), and 6 is not taken for it.
        draw(s, 6);
        CHECK(is(s.Presents(true, kBuilds), 6) && !s.InStep());
    }
    // Two threads, with the renderer always at the next frame by the time one is presented, or never: with nothing
    // lost, each picture is told either way.
    for (const bool ahead : {true, false}) {
        eyes::SlotsComing s;
        s.StartAgain();
        if (ahead) draw(s, 3);
        for (int i = 4; i < 40; ++i) {
            draw(s, i);
            CHECK(s.InStep() && is(s.Presents(false, kPresents), ahead ? i - 1 : i));
        }
    }
    {
        // Something else is presented before the renderer has come to 4, and 5 could not be used.
        eyes::SlotsComing s;
        s.StartAgain();
        s.Built(4);
        CHECK(!s.Presents(false, kPresents).known);
        s.Asked(4, kBuilds);
        CHECK(is(s.Presents(false, kPresents), 4));
        draw(s, 5);
        CHECK(is(s.Presents(false, kPresents), 5));
        draw(s, 6);
        CHECK(is(s.Presents(true, kPresents), 6) && s.InStep());
    }
    {
        // Flat frames built before anything is presented here (VR comes up in play). The renderer is never ahead.
        eyes::SlotsComing s;
        for (int i = 0; i < 20; ++i) s.Built(std::nullopt);
        CHECK(!s.InStep());
        s.StartAgain();
        for (int i = 4; i < 20; ++i) {
            draw(s, i);
            CHECK(is(s.Presents(false, kPresents), i));
        }
        // A menu opens and closes. Whether a frame is flat is known without its picture.
        draw(s, 4);
        s.Built(std::nullopt);
        CHECK(is(s.Presents(false, kPresents), 4) && is(s.Presents(false, kPresents), std::nullopt) && !s.InStep());
    }
    {
        // The menu's first frame has a slot and no scene, so its picture is never asked for.
        eyes::SlotsComing s;
        s.StartAgain();
        s.Built(4);
        for (int i = 0; i < 9; ++i) {
            s.Built(std::nullopt);
            s.Presents(false, kPresents);
        }
        CHECK(!s.InStep());
        s.StartAgain();
        draw(s, 5);
        CHECK(is(s.Presents(false, kPresents), 5));
    }
    {
        // Frames that are never presented (a window that is hidden).
        eyes::SlotsComing s;
        s.StartAgain();
        for (int i = 4; i < 8; ++i) draw(s, i);
        CHECK(s.InStep());
        draw(s, 4);
        CHECK(!s.InStep());
        s.StartAgain();
        // One is not presented, and that shows as soon as the renderer is ahead.
        draw(s, 5);
        draw(s, 6);
        draw(s, 7);
        CHECK(s.InStep() && is(s.Presents(false, kPresents), 6) && !s.InStep());
    }
    {
        // The slots go round, and the next frame's is never that of one on its way or of the one that is being shown.
        eyes::SlotsComing s;
        s.StartAgain();
        const int shown = 0;
        draw(s, shown);
        CHECK(is(s.Presents(false, kPresents), shown));
        int built = 0;
        for (; s.InStep(); ++built) {
            const int next = (shown + 1 + built) % eyes::SlotsComing::kSlots;
            CHECK(next != shown);
            draw(s, next);
        }
        CHECK(built == eyes::SlotsComing::kSlots - 1);
    }
    {
        // The presenting thread stands still, with two frames behind the one it is at. None of them is lost by that.
        eyes::SlotsComing s;
        s.StartAgain();
        draw(s, 4);
        draw(s, 5);
        s.Built(6);
        CHECK(s.InStep() && is(s.Presents(false, kPresents), 4));
        s.Asked(6, kBuilds);
        CHECK(is(s.Presents(false, kPresents), 5) && is(s.Presents(false, kPresents), 6) && s.InStep());
    }
    {
        // A slot comes round again while one of that slot that was never asked for is still there.
        eyes::SlotsComing s;
        s.StartAgain();
        s.Built(4);
        draw(s, 4);
        CHECK(is(s.Presents(true, kPresents), 4) && !s.InStep() && !s.Presents(true, kPresents).known);
    }
}

// The stack of a view call, innermost first, as Tiny Tina's Wonderlands has it: the view's functions, the engine's Draw and the game's own.
void TestDrawIsFoundPastOurOwnFrames() {
    constexpr std::uintptr_t kView = 1, kCalc = 2, kEngineDraw = 3, kGameDraw = 4, kViewport = 5, kTick = 6;
    const std::unordered_set<std::uintptr_t> views{kView, kCalc};
    const std::vector<std::uintptr_t> above{kEngineDraw, kGameDraw, kViewport};
    CHECK(eyes::FunctionsAbove({0, 0, kView, kCalc, kEngineDraw, kGameDraw, kViewport, kTick}, views, 3) == above);
    // 3D has drawn, and its detour of CalcSceneView is between the engine's and Draw.
    CHECK(eyes::FunctionsAbove({0, 0, kView, kCalc, 0, 0, 0, kEngineDraw, kGameDraw, kViewport, kTick}, views, 3) == above);
    CHECK(eyes::FunctionsAbove({0, 0, kView, 0, 0, kCalc, 0, 0, 0, 0, 0, kEngineDraw}, views, 3) == std::vector<std::uintptr_t>{kEngineDraw});
    CHECK(eyes::FunctionsAbove({0, kEngineDraw, kGameDraw}, views, 3).empty());
    CHECK(eyes::FunctionsAbove({0, kEngineDraw, kCalc}, views, 3).empty());
}

// Draw is let go in a menu, where a click asks for a view under another of the viewport client's functions, nearer than
// Draw's and with other arguments. It is Draw that is found again.
void TestDrawFoundAgainIsTheSame() {
    struct Place {
        std::size_t offset, slot;
    };
    constexpr std::uintptr_t kView = 1, kDraw = 2, kViewport = 3, kClick = 4, kController = 5, kOtherBase = 6;
    const auto place = [](std::uintptr_t function) -> std::optional<Place> {
        if (function == kDraw) return Place{0x28, 0x20};
        if (function == kClick) return Place{0x28, 0x38};
        if (function == kOtherBase) return Place{0x30, 0x20};
        return std::nullopt;
    };
    const std::unordered_set<std::uintptr_t> views{kView};
    const auto finds = [&](eyes::DrawChoice& choice, const std::vector<std::uintptr_t>& stack) {
        const auto found = choice.Nearest(eyes::FunctionsAbove(stack, views, 3), place);
        return found ? found->first : std::uintptr_t{0};
    };
    const std::vector<std::uintptr_t> frame{0, kView, 0, 0, kDraw, kViewport}, click{0, kView, 0, kController, kClick, kViewport},
        both{0, kView, 0, kClick, kDraw, kViewport}, otherBase{0, kView, kOtherBase, kDraw};

    eyes::DrawChoice choice;
    CHECK(finds(choice, frame) == kDraw);
    choice.DrewBothEyes();
    for (int lost = 0; lost < 3; ++lost) {
        CHECK(finds(choice, click) == 0);
        CHECK(finds(choice, both) == kDraw);
        CHECK(finds(choice, otherBase) == kDraw);
        CHECK(finds(choice, frame) == kDraw);
    }

    // Until one has drawn both eyes any will do, and one that was taken in error does not keep Draw out.
    eyes::DrawChoice first;
    CHECK(finds(first, click) == kClick);
    CHECK(finds(first, frame) == kDraw);
    first.DrewBothEyes();
    CHECK(finds(first, both) == kDraw);
}

void TestSaidAgain() {
    eyes::SaidAgain said;
    CHECK(said.Says(5) && !said.Says(6) && !said.Says(60004) && said.Says(60005));
    CHECK(said.Times() == 4);
    int lines = 0;
    for (std::uint64_t now = 100000; now < 100000000; now += 1000) lines += said.Says(now);
    CHECK(lines == 18);
}

// The engine's Draw is looked for as long as 3D is on, and for what follows the head at first only.
void TestDrawLooks() {
    const auto looks = [](eyes::DrawLooks& d, int calls, bool wanted, bool holds) {
        int n = 0;
        for (int i = 0; i < calls; ++i) n += d.Next(wanted, holds);
        return n;
    };
    eyes::DrawLooks d;
    CHECK(looks(d, 10000, false, false) == 600 && d.Late());
    // 3D goes on: from the start again. The function that was found draws no views in a menu, and is found once more after.
    CHECK(looks(d, 600, true, false) == 600);
    d.Missed(true);
    CHECK(looks(d, 600, true, false) == 600 && looks(d, 6100, true, false) >= 99);
    // Off, with something of the engine's still held, which it takes a Draw to give back.
    CHECK(looks(d, 6100, false, true) >= 99 && looks(d, 6100, false, false) == 0);
    d.LetGo();
    CHECK(looks(d, 10000, false, false) == 600);
    d.LetGo();
    d.Missed(false);
    CHECK(looks(d, 10000, false, false) == 0);
}

// A function that is not on the stack for an hour, in a menu or a load, is found when it is there again.
void TestLooks() {
    eyes::Looks l;
    int looked = 0;
    for (int i = 0; i < 600; ++i) looked += l.Next(true);
    CHECK(looked == 600 && !l.Late());
    for (int i = 0; i < 60000; ++i) looked += l.Next(true);
    CHECK(l.Late() && looked > 600 + 900 && looked < 600 + 1000);
    // Whatever its place among a frame's calls, it is come to.
    for (int calls = 1; calls <= 20; ++calls) {
        int until = 0;
        for (bool found = false; !found && until < 10000; ++until) found = l.Next(true) && until % calls == calls - 1;
        CHECK(until <= 61 * calls);
    }
    // Nobody waits for it: no more is spent on it, until somebody does.
    for (int i = 0; i < 1000; ++i) CHECK(!l.Next(false));
    bool again = false;
    for (int i = 0; i < 61; ++i) again |= l.Next(true);
    CHECK(again);
    l.Again();
    CHECK(!l.Late() && l.Next(false));
    l.Stop();
    CHECK(l.Late() && !l.Next(false));
    // Without 3D it is done with after the first ones, as said by Late.
    eyes::Looks once;
    int calls = 0;
    while (!once.Late()) looked = once.Next(false) ? ++calls : calls;
    CHECK(looked == 600);
}

void TestSamePlace() {
    using Now = eyes::SamePlace::Now;
    eyes::SamePlace p;
    const auto look = [&](std::optional<std::size_t> at, int times) {
        Now now = Now::Looking;
        for (int i = 0; i < times && p.Looks(); ++i) now = p.Look(at);
        return now;
    };
    // Eight in a row, that neither another place nor a view without one comes between.
    CHECK(look(0x100, 7) == Now::Looking && look(0x200, 7) == Now::Looking && look({}, 1) == Now::Looking && look(0x100, 7) == Now::Looking && !p.At());
    CHECK(look(0x100, 1) == Now::Found && p.At() == std::optional<std::size_t>{0x100} && !p.Looks());
    // An engine that has none is not looked through for good, and a menu that has none for a while is no such engine.
    p = {};
    CHECK(look({}, 600) == Now::Looking && look(0x100, 8) == Now::Found);
    p = {};
    CHECK(look({}, 1199) == Now::Looking && look({}, 1) == Now::GivenUp && !p.Looks() && !p.At());
    // Found with the last look is found.
    p = {};
    CHECK(look({}, 1192) == Now::Looking && look(0x100, 8) == Now::Found && p.At());
    // A second or two in vain is late, up to when it is found after all.
    p = {};
    CHECK(!p.Late() && look({}, 59) == Now::Looking && !p.Late() && look({}, 1) == Now::Looking && p.Late());
    CHECK(look(0x100, 8) == Now::Found && !p.Late());
    p = {};
    CHECK(look({}, 1200) == Now::GivenUp && p.Late());
}

void TestSettledSize() {
    eyes::SettledSize s;
    CHECK(!s.Is(1280, 720, 5000) && !s.Is(1280, 720, 5299) && s.Is(1280, 720, 5300) && s.Is(1280, 720, 9000));
    // Two seconds of dragging at 100 frames a second.
    int made = 0;
    for (int i = 1; i <= 200; ++i) made += s.Is(1280 + i, 720, 9000 + static_cast<std::uint64_t>(i) * 10);
    CHECK(made == 0 && !s.Is(1480, 720, 11200) && s.Is(1480, 720, 11300));
    // Back to a size it had is a new one too.
    CHECK(!s.Is(1280, 720, 11400) && !s.Is(1480, 720, 11500) && !s.Is(1480, 720, 11600));
}

// An engine's console: a setting has the value of whoever set it from the highest place, and the menus are below
// the console. An older engine keeps no more than the value and the place.
struct FakeConsole : eyes::EngineSettings {
    struct Value {
        std::optional<float> menu, console;
    };
    std::map<std::wstring, Value> values;
    bool older = false, world = true;
    int finished = 0, changed = 0;
    // What the game's menu shows, whether or not it reached the console. Empty where the game does not say.
    std::map<std::wstring, float> shown;
    std::set<std::wstring> without;
    int asked = 0;

    bool Has(const wchar_t* name) override { return !without.contains(name); }
    float Get(const wchar_t* name) override {
        ++asked;
        const Value& v = values[name];
        return v.console ? *v.console : v.menu.value_or(0.f);
    }
    void Set(const wchar_t* name, float value) override {
        ++changed;
        values[name].console = value;
    }
    void Unset(const wchar_t* name) override {
        if (!older) values[name].console.reset();
    }
    bool Finish() override {
        finished += world;
        return world;
    }
    std::optional<float> Menu(const wchar_t* name) override {
        const auto at = shown.find(name);
        return at == shown.end() ? std::nullopt : std::optional(at->second);
    }
    void Menu(const wchar_t* name, float value) {
        if (!older || !values[name].console) values[name].menu = value;
    }
    void Choose(const wchar_t* name, float value) {
        shown[name] = value;
        Menu(name, value);
    }
};

constexpr eyes::HeldSetting kHeld[] = {{L"occlusion", 0}, {L"frames", 0}};

// High on Life's crosshair is projected from a point 40.96 m out, and stood beside the shot from a head that leaned.
void TestAimPointTraced() {
    struct Params {
        bool traced = false;
        float point[3] = {1, 2, 4096};
    };
    const aim_point::Block block{offsetof(Params, traced), 1, offsetof(Params, point), sizeof(float) * 3};
    int traces = 0;
    const auto ask = [&](bool traced, bool player) {
        Params p;
        p.traced = traced;
        aim_point::Answer(block, reinterpret_cast<std::uint8_t*>(&p), [&] { return player; },
                          [&](std::uint8_t* point) {
                              ++traces;
                              const float hit[3] = {1, 2, 260};
                              std::memcpy(point, hit, sizeof hit);
                          });
        CHECK(p.traced == traced && p.point[0] == 1);
        return p.point[2];
    };
    CHECK(ask(false, true) == 260 && traces == 1);
    CHECK(ask(true, true) == 4096 && ask(false, false) == 4096 && traces == 1);  // a shot's, and another's
}

// High on Life's shots landed a degree below the mark in a headset, which was put straight ahead of the camera.
void TestAimPointAsker() {
    aim_point::Asker asker;
    bool there = true;
    const auto take = [&](std::uint64_t now) { return asker.Take(now, [&](std::uintptr_t c, std::int32_t index) { return there && c == 0x1000 && index == 7; }); };
    CHECK(take(5000) == 0);
    asker.Note(0x1000, 7, 5000);
    CHECK(take(5010) == 0x1000);
    CHECK(take(5010) == 0);  // the gun is away: nothing asks any more
    asker.Note(0x1000, 7, 5000);
    CHECK(take(9000) == 0);  // asked long before the headset came on
    asker.Note(0x1000, 7, 9000);
    there = false;
    CHECK(take(9010) == 0);  // and one that is gone is not called

    // Kenny, level, with the ground 8 m off a degree below that.
    const double down = std::sin(1.0 / 180 * 3.14159265358979), ahead = std::cos(1.0 / 180 * 3.14159265358979);
    const cu::FVector eye{100, 200, 246};
    const auto to = [&](double cm) { return cu::FVector{eye.X + ahead * cm, eye.Y, eye.Z - down * cm}; };
    const auto world = [](const cu::FVector&) { return 8000.0; };
    const auto met = aim_point::WayTo(eye, {to(800), true}, world);
    CHECK(met && std::abs(met->dir.Z + down) < 1e-9 && std::abs(met->dir.X - ahead) < 1e-9 && std::abs(met->along - 800) < 1e-6);
    // The game's trace ends at 40.96 m, and what is shot at may be further.
    const auto beyond = aim_point::WayTo(eye, {to(4096), false}, world);
    CHECK(beyond && std::abs(beyond->dir.Z + down) < 1e-9 && beyond->along == 8000);
    CHECK(!aim_point::WayTo(eye, {eye, true}, world));
}

// The Outer Worlds' left eye flickered as the sky's light was taken a step a frame, and each eye is a frame of its own.
void TestSkyTakenWhole() {
    const std::wstring sky = L"r.SkyLight.RealTimeReflectionCapture.TimeSlice";
    FakeConsole c;
    c.Menu(sky.c_str(), 1);
    eyes::HeldSettings held(c, eyes::kHeldApart);
    held.Hold();
    CHECK(c.Get(sky.c_str()) == 0);
    CHECK(held.GiveBack() && c.Get(sky.c_str()) == 1);
}

void TestSettingsHeld() {
    for (const bool older : {false, true}) {
        FakeConsole c;
        c.older = older;
        c.Menu(L"occlusion", 1);
        eyes::HeldSettings held(c, kHeld);
        CHECK(held.GiveBack() && c.finished == 0);
        for (int i = 0; i < 10; ++i) held.Hold();
        CHECK(c.Get(L"occlusion") == 0 && c.changed == 1 && c.finished == 1);
        CHECK(held.GiveBack() && c.Get(L"occlusion") == 1 && c.finished == 2);
        // The game's menu has it back, where the engine can give it that.
        CHECK(c.values[L"occlusion"].console.has_value() == older);
        CHECK(!c.values[L"frames"].console);
        const int changed = c.changed;
        CHECK(held.GiveBack() && c.changed == changed);
        // And again.
        held.Hold();
        CHECK(c.Get(L"occlusion") == 0 && held.GiveBack() && c.Get(L"occlusion") == 1);
        // A frame limit need not be a whole number.
        c.Menu(L"frames", 59.94f);
        if (older) c.values[L"frames"].console = 59.94f;
        held.Hold();
        CHECK(c.Get(L"frames") == 0 && held.GiveBack() && c.Get(L"frames") == 59.94f);
    }
}

void TestSettingsChangedMeanwhile() {
    for (const bool older : {false, true}) {
        FakeConsole c;
        c.older = older;
        c.Menu(L"occlusion", 1);
        c.Menu(L"frames", 1);
        eyes::HeldSettings held(c, kHeld);
        held.Hold();
        // By the console, between two looks: that stays as 3D goes off.
        c.values[L"occlusion"].console = 3.f;
        CHECK(held.GiveBack() && c.Get(L"occlusion") == 3 && c.Get(L"frames") == 1);
        // Seen by a look, it is held again and is what the game gets back.
        c.values[L"occlusion"].console = 1.f;
        held.Hold();
        c.values[L"occlusion"].console = 2.f;
        held.Hold();
        CHECK(c.Get(L"occlusion") == 0 && held.GiveBack() && c.Get(L"occlusion") == 2);
    }
    // In the menu, which newer engines remember under what the console holds.
    FakeConsole c;
    c.Menu(L"frames", 2);
    eyes::HeldSettings held(c, kHeld);
    held.Hold();
    c.Menu(L"frames", 1);
    held.Hold();
    CHECK(c.Get(L"frames") == 0 && held.GiveBack() && c.Get(L"frames") == 1);
    // One the game had set by the console itself is set so again, over what its menu has.
    c.Menu(L"occlusion", 1);
    c.values[L"occlusion"].console = 4.f;
    held.Hold();
    CHECK(c.Get(L"occlusion") == 0 && held.GiveBack() && c.Get(L"occlusion") == 4 && c.values[L"occlusion"].console);
    // One it sets back every time is left to it.
    int times = 0;
    for (int i = 0; i < 100; ++i) {
        c.values[L"occlusion"].console = 5.f;
        held.Hold();
        times += c.Get(L"occlusion") == 0;
    }
    CHECK(times == 20 && held.GiveBack() && c.Get(L"occlusion") == 5);
}

void TestHandsRootedAtWorld() {
    profile::Profile p = profile::Parse("schema = 1\n[vr]\nhands = [\"game_instance.Arms\", \"pawn.Arms\"]\nhands_scale = 2\n", "hands");
    view::RootPathsAtWorld(p);
    CHECK(p.vr.hands[0].root == "world" && p.vr.hands[0].segments.size() == 2 && p.vr.hands[1].root == "pawn");
}

void TestHeldRootedAtWorld() {
    profile::Profile p = profile::Parse("schema = 1\n[held]\nobject = \"game_instance.Item\"\nmeshes = [\"A\"]\nbody = \"game_instance.Body\"\narms = [\"arm\"]\nshare = 1\nwhile = \"game_instance.Act\"\n", "held");
    view::RootPathsAtWorld(p);
    CHECK(p.held->object.root == "world" && p.held->body.root == "world" && p.held->action->root == "world");
}

void TestHeadPiecesRootedAtWorld() {
    profile::Profile p = profile::Parse("schema = 1\n[head]\npieces = [\"game_instance.Hair\", \"pawn.Hair\"]\n", "pieces");
    view::RootPathsAtWorld(p);
    CHECK(p.head->pieces[0].root == "world" && p.head->pieces[0].segments.size() == 2 && p.head->pieces[1].root == "pawn");
}

// Subnautica 2 (5.7) turns frame generation on each time a level begins or ends, and one frame of it with both eyes drawn
// stopped the graphics card for good.
void TestSettingsAlwaysHeld() {
    FakeConsole c;
    c.without.insert(L"occlusion");
    c.values[L"occlusion"].console = 7.f;
    eyes::HeldSettings made(c, kHeld, true);
    CHECK(made.Hold() && c.changed == 0 && c.asked == 1);  // one the engine does not have is not asked for
    for (int i = 0; i < 100; ++i) {
        c.values[L"frames"].console = 1.f;
        CHECK(!made.Hold() && c.Get(L"frames") == 0);  // a frame with it may be on its way
        CHECK(made.Hold());
    }
    c.values[L"frames"].console = 1.f;
    c.world = false;
    CHECK(!made.Hold() && c.Get(L"frames") == 1);  // and no frame may have both eyes
    c.world = true;
    CHECK(!made.Hold() && made.Hold() && made.GiveBack() && c.Get(L"frames") == 1 && c.Get(L"occlusion") == 7);
}

// System Shock (4.27) does not open a setting to its menu again, and its V-Sync did nothing after VR until a restart.
void TestMenuFollowed() {
    for (const bool older : {false, true}) {
        FakeConsole c;
        c.older = older;
        c.Choose(L"frames", 60);
        eyes::HeldSettings held(c, kHeld);
        CHECK(!held.Follows());
        held.Hold();
        CHECK(c.Get(L"frames") == 0 && !held.Follows());
        CHECK(held.GiveBack() && c.Get(L"frames") == 60 && held.Follows() == older);
        c.Choose(L"frames", 30);
        CHECK(c.Get(L"frames") == (older ? 60 : 30));
        c.world = false;
        held.Follow();
        CHECK(c.Get(L"frames") == (older ? 60 : 30));
        c.world = true;
        held.Follow();
        CHECK(c.Get(L"frames") == 30);
        // What the game does by the console itself is left alone, and so is a menu that shows what it did.
        const int changed = c.changed;
        held.Follow();
        CHECK(c.changed == changed);
        c.values[L"frames"].console = 5.f;
        held.Follow();
        CHECK(c.Get(L"frames") == 5);
        c.values[L"frames"].console = older ? std::optional(30.f) : std::nullopt;
        // Chosen while it is held.
        held.Hold();
        c.Choose(L"frames", 90);
        CHECK(c.Get(L"frames") == 0 && held.GiveBack() && c.Get(L"frames") == 90);
        const int before = c.changed;
        held.Follow();
        CHECK(c.changed == before && c.Get(L"frames") == 90);
    }
    // ABZU's engine (4.12) does not open them again either, and does not say what they are at.
    struct Silent : FakeConsole {
        eyes::ToldSettings told;
        float Get(const wchar_t* name) override { return told.At(name, FakeConsole::Menu(name)); }
        void Set(const wchar_t* name, float value) override {
            FakeConsole::Set(name, value);
            told.Told(name, value);
        }
    } silent;
    silent.older = true;
    eyes::HeldSettings pace(silent, std::span(&kHeld[1], 1));
    CHECK(uht::test::Throws([&] { pace.Hold(); }) && silent.changed == 0 && !pace.Any());
    silent.Choose(L"frames", 60);
    pace.Hold();
    CHECK(silent.FakeConsole::Get(L"frames") == 0 && pace.GiveBack() && silent.FakeConsole::Get(L"frames") == 60);
    silent.Choose(L"frames", 30);
    pace.Follow();
    CHECK(silent.FakeConsole::Get(L"frames") == 30);
    pace.Hold();
    CHECK(silent.FakeConsole::Get(L"frames") == 0 && pace.GiveBack() && silent.FakeConsole::Get(L"frames") == 30);
    // Edith Finch's says neither, and its user settings have vsync but no frame limit: vsync is held without it, given
    // back, and the player's choice after that is followed.
    constexpr eyes::HeldSetting kPace[] = {{L"limit", 1000}, {L"vsync", 0}};
    Silent finch;
    finch.older = true;
    finch.without.insert(L"limit");
    finch.Choose(L"vsync", 1);
    eyes::HeldSettings both(finch, kPace);
    both.Hold();
    CHECK(finch.FakeConsole::Get(L"vsync") == 0 && !finch.values[L"limit"].console);
    CHECK(both.GiveBack() && finch.FakeConsole::Get(L"vsync") == 1 && !finch.values[L"limit"].console);
    finch.Choose(L"vsync", 0);
    both.Follow();
    CHECK(finch.FakeConsole::Get(L"vsync") == 0);
    // One that is at the held value already is not closed by this, and nothing of it is followed.
    FakeConsole c;
    c.older = true;
    c.Choose(L"frames", 0);
    eyes::HeldSettings held(c, kHeld);
    held.Hold();
    CHECK(c.changed == 0 && held.GiveBack() && !held.Follows());
}

// Between two levels the engine cannot be asked for anything. Nothing is changed then, and nothing forgotten.
void TestSettingsBetweenLevels() {
    FakeConsole c;
    c.Menu(L"occlusion", 1);
    eyes::HeldSettings held(c, kHeld);
    c.world = false;
    held.Hold();
    CHECK(c.Get(L"occlusion") == 1 && c.changed == 0 && held.GiveBack());
    c.world = true;
    held.Hold();
    c.world = false;
    for (int i = 0; i < 1000; ++i) CHECK(!held.GiveBack());
    CHECK(c.Get(L"occlusion") == 0);
    c.world = true;
    CHECK(held.GiveBack() && c.Get(L"occlusion") == 1);
}

// An entry that cannot be written stays known, for as long as the engine may call through it.
void TestEntriesPutBack() {
    constexpr std::uintptr_t kOurs = 0x1111, kEngine = 0x2222, kOther = 0x3333;
    std::vector<std::string> said;
    const auto put = [&](const std::vector<std::uintptr_t>& entries) {
        return eyes::PutEntriesBack(entries, kOurs, kEngine, "Draw", [&](const std::string& why) { said.push_back(why); });
    };
    std::uintptr_t table[3] = {kOurs, kOther, kOurs};
    const auto at = [&](int i) { return reinterpret_cast<std::uintptr_t>(&table[i]); };
    CHECK(put({at(0), at(1), at(2)}).empty() && said.empty());
    CHECK(table[0] == kEngine && table[1] == kOther && table[2] == kEngine);
    // SwapSlot refuses an entry that does not lie on a pointer's boundary, as one whose page will not open.
    alignas(8) std::uint8_t bytes[16] = {};
    std::memcpy(bytes + 4, &kOurs, sizeof kOurs);
    const auto odd = reinterpret_cast<std::uintptr_t>(bytes + 4);
    table[0] = kOurs;
    CHECK((put({odd, at(0)}) == std::vector<std::uintptr_t>{odd}) && said.size() == 1);
    CHECK(table[0] == kEngine);
    CHECK((put({odd}) == std::vector<std::uintptr_t>{odd}));
}

// The Outer Worlds ended as 3D came on: Direct3D's own data has a value that points into Direct3D, and it was called as an object.
void TestObjectOf() {
    struct Object {
        virtual void First() {}
        virtual void Second() {}
        virtual void Third() {}
    } object;
    static const std::array<std::uintptr_t, 4> kNoFunctions{1, 2, 3, 4};
    const std::uintptr_t data = reinterpret_cast<std::uintptr_t>(kNoFunctions.data());
    static const std::uintptr_t kCode = reinterpret_cast<std::uintptr_t>(&TestSamePlace);
    static const std::array<std::uintptr_t, 3> kTwoFunctions{kCode, kCode, data};
    const std::uintptr_t two = reinterpret_cast<std::uintptr_t>(kTwoFunctions.data()), none = 0;
    const cameraunlock::memory::ProcessMemory mem;
    constexpr const wchar_t* kThis[] = {nullptr};
    constexpr const wchar_t* kOther[] = {L"kernel32.dll"};
    const auto is = [&](const void* p, const auto& modules) { return com::IsObjectOf(mem, reinterpret_cast<std::uintptr_t>(p), modules); };
    CHECK(is(&object, kThis));
    CHECK(!is(&object, kOther));
    CHECK(!is(&data, kThis));
    CHECK(!is(&two, kThis));
    CHECK(!is(&none, kThis));
    CHECK(!is(nullptr, kThis));
}

}  // namespace

int main() {
    uht::test::Run("TestMeasuredFov", [] { TestMeasuredFov(); });
    uht::test::Run("TestBestAxisCrosshair", [] { TestBestAxisCrosshair(); });
    uht::test::Run("TestViewShapeLine", [] { TestViewShapeLine(); });
    uht::test::Run("TestHorizontalTan", [] { TestHorizontalTan(); });
    uht::test::Run("TestTorsoYaw", [] { TestTorsoYaw(); });
    uht::test::Run("TestWeaponFovOverwrite", [] { TestWeaponFovOverwrite(); });
    uht::test::Run("TestTurnedToSide", [] { TestTurnedToSide(); });
    uht::test::Run("TestFlight", [] { TestFlight(); });
    uht::test::Run("TestPlayerAmong", [] { TestPlayerAmong(); });
    uht::test::Run("TestHideByPlayers", [] { TestHideByPlayers(); });
    uht::test::Run("TestHeadlessMap", [] { TestHeadlessMap(); });
    uht::test::Run("TestFlag", [] { TestFlag(); });
    uht::test::Run("TestCopyTries", [] { TestCopyTries(); });
    uht::test::Run("TestFindBoneMap", [] { TestFindBoneMap(); });
    uht::test::Run("TestHeldField", [] { TestHeldField(); });
    uht::test::Run("TestHeldMemory", [] { TestHeldMemory(); });
    uht::test::Run("TestLookDue", [] { TestLookDue(); });
    uht::test::Run("TestWaiting", [] { TestWaiting(); });
    uht::test::Run("TestFrameViews", [] { TestFrameViews(); });
    uht::test::Run("TestLevelHold", [] { TestLevelHold(); });
    uht::test::Run("TestTrustedScene", [] { TestTrustedScene(); });
    uht::test::Run("TestNeverTrusted", [] { TestNeverTrusted(); });
    uht::test::Run("TestScenesTurnWrong", [] { TestScenesTurnWrong(); });
    uht::test::Run("TestWrongIn3dAlone", [] { TestWrongIn3dAlone(); });
    uht::test::Run("TestWrongFunctionTaken", [] { TestWrongFunctionTaken(); });
    uht::test::Run("TestFirstAsked", [] { TestFirstAsked(); });
    uht::test::Run("TestGivenBack", [] { TestGivenBack(); });
    uht::test::Run("TestUnseenScenes", [] { TestUnseenScenes(); });
    uht::test::Run("TestOriginals", [] { TestOriginals(); });
    uht::test::Run("TestOverridden", [] { TestOverridden(); });
    uht::test::Run("TestAsksEngine", [] { TestAsksEngine(); });
    uht::test::Run("TestByPanel", [] { TestByPanel(); });
    uht::test::Run("TestOnlyAt", [] { TestOnlyAt(); });
    uht::test::Run("TestLent", [] { TestLent(); });
    uht::test::Run("TestUnderDraw", [] { TestUnderDraw(); });
    uht::test::Run("TestOneByOne", [] { TestOneByOne(); });
    uht::test::Run("TestParticleLights", [] { TestParticleLights(); });
    uht::test::Run("TestDecals", [] { TestDecals(); });
    uht::test::Run("TestGamesBetweenOurs", [] { TestGamesBetweenOurs(); });
    uht::test::Run("TestEmptyEngineField", [] { TestEmptyEngineField(); });
    uht::test::Run("TestKeptObjects", [] { TestKeptObjects(); });
    uht::test::Run("TestKeptPlayer", [] { TestKeptPlayer(); });
    uht::test::Run("TestAddedPlayer", [] { TestAddedPlayer(); });
    uht::test::Run("TestStandingTurns", [] { TestStandingTurns(); });
    uht::test::Run("TestStandingBase", [] { TestStandingBase(); });
    uht::test::Run("TestFreeAim", [] { TestFreeAim(); });
    uht::test::Run("TestStandingPlaces", [] { TestStandingPlaces(); });
    uht::test::Run("TestWorldClock", [] { TestWorldClock(); });
    uht::test::Run("TestHudSight", [] { TestHudSight(); });
    uht::test::Run("TestHudSightRaised", [] { TestHudSightRaised(); });
    uht::test::Run("TestHudSightCarried", [] { TestHudSightCarried(); });
    uht::test::Run("TestHudSights", [] { TestHudSights(); });
    uht::test::Run("TestHudsView", [] { TestHudsView(); });
    uht::test::Run("TestHeadOff", [] { TestHeadOff(); });
    uht::test::Run("TestSlotsComing", [] { TestSlotsComing(); });
    uht::test::Run("TestStandingLens", [] { TestStandingLens(); });
    uht::test::Run("TestStandingMark", [] { TestStandingMark(); });
    uht::test::Run("TestAbzuStroke", [] { TestAbzuStroke(); });
    uht::test::Run("TestAbzuLook", [] { TestAbzuLook(); });
    uht::test::Run("TestAbzuStep", [] { TestAbzuStep(); });
    uht::test::Run("TestWallHold", [] { TestWallHold(); });
    uht::test::Run("TestSeenVolume", [] { TestSeenVolume(); });
    uht::test::Run("TestWorkOut", [] { TestWorkOut(); });
    uht::test::Run("TestStandingReticle", [] { TestStandingReticle(); });
    uht::test::Run("TestStandingGlass", [] { TestStandingGlass(); });
    uht::test::Run("TestFindSettings", [] { TestFindSettings(); });
    uht::test::Run("TestFlatFor", [] { TestFlatFor(); });
    uht::test::Run("TestDrawIsFoundPastOurOwnFrames", [] { TestDrawIsFoundPastOurOwnFrames(); });
    uht::test::Run("TestDrawFoundAgainIsTheSame", [] { TestDrawFoundAgainIsTheSame(); });
    uht::test::Run("TestSaidAgain", [] { TestSaidAgain(); });
    uht::test::Run("TestDrawLooks", [] { TestDrawLooks(); });
    uht::test::Run("TestLooks", [] { TestLooks(); });
    uht::test::Run("TestSamePlace", [] { TestSamePlace(); });
    uht::test::Run("TestObjectOf", [] { TestObjectOf(); });
    uht::test::Run("TestSettledSize", [] { TestSettledSize(); });
    uht::test::Run("TestAimPointTraced", [] { TestAimPointTraced(); });
    uht::test::Run("TestAimPointAsker", [] { TestAimPointAsker(); });
    uht::test::Run("TestSkyTakenWhole", [] { TestSkyTakenWhole(); });
    uht::test::Run("TestSettingsHeld", [] { TestSettingsHeld(); });
    uht::test::Run("TestSettingsChangedMeanwhile", [] { TestSettingsChangedMeanwhile(); });
    uht::test::Run("TestHandsRootedAtWorld", [] { TestHandsRootedAtWorld(); });
    uht::test::Run("TestHeldRootedAtWorld", [] { TestHeldRootedAtWorld(); });
    uht::test::Run("TestHeadPiecesRootedAtWorld", [] { TestHeadPiecesRootedAtWorld(); });
    uht::test::Run("TestSettingsAlwaysHeld", [] { TestSettingsAlwaysHeld(); });
    uht::test::Run("TestMenuFollowed", [] { TestMenuFollowed(); });
    uht::test::Run("TestSettingsBetweenLevels", [] { TestSettingsBetweenLevels(); });
    uht::test::Run("TestEntriesPutBack", [] { TestEntriesPutBack(); });
    uht::test::Run("TestCopyAround", [] { TestCopyAround(); });
    uht::test::Run("TestDetourWithNoMemoryNear", [] { TestDetourWithNoMemoryNear(); });
    return uht::test::Tally();
}
