// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

#include <intrin.h>

#include <cameraunlock/hooks/hook_manager.h>

#include "addresses.h"
#include "aim_stub.h"
#include "discover.h"
#include "eye_lens.h"
#include "eye_stubs.h"
#include "image.h"
#include "check.h"
#include "crosshair_place.h"
#include "imports.h"
#include "kind_switch.h"
#include "pointer_fit.h"
#include "red_frame.h"
#include "red_path.h"
#include "red_value.h"
#include "rtti.h"
#include "stereo_sites.h"
#include "view_pose.h"
#include "weapon_view.h"

namespace uht::red::profile_tests {
void Run();
}
namespace uht::red::lean_tests { void Run(); }

namespace {

using namespace uht::red;

const std::vector<image::Section> kSections = {{".text", 0x1000, 0x1000}, {".rdata", 0x5000, 0x1000}, {".data", 0x9000, 0x1000}};

void TheAddressFileIsReadByHashAndSymbol() {
    const std::string text =
        R"j({"Linker map timestamp": "1a2b3c4d (Thu Jan 01 00:00:00 2026)","note": "skipped","Addresses": [)j"
        R"j({"hash": "123456","note": "skipped","symbol": "Fixture::Made","offset": "0001:00000abc"},)j"
        R"j({"hash": "7","offset": "0003:00000010"},)j"
        R"j({"hash": "8","offset": "0001:00000020"},{"hash": "8","offset": "0001:00000030"}]})j";
    const addresses::File f = addresses::File::Parse(text, kSections);
    CHECK(f.Timestamp() == 0x1a2b3c4d);
    CHECK(f.Count() == 4);
    CHECK(f.Rva(123456u) == 0x1000u + 0xabcu);
    CHECK(f.Rva("Fixture::Made") == 0x1000u + 0xabcu);
    CHECK(f.Rva(7u) == 0x9010u);
    std::string why;
    CHECK(!f.Rva(8u, &why) && why.find("more than one") != std::string::npos);
    CHECK(!f.Rva(9u, &why) && why.find("no entry") != std::string::npos);
    CHECK(uht::test::Throws([] { addresses::File::Parse(R"j({"Addresses": []})j", kSections); }));
    CHECK(uht::test::Throws([] {
        addresses::File::Parse(R"j({"Linker map timestamp": "1 x","Addresses": [{"hash": "1","offset": "0009:00000000"}]})j", kSections);
    }));
    // An offset past its section's end would put a read or a hook outside the exe.
    const addresses::File edge = addresses::File::Parse(
        R"j({"Linker map timestamp": "1 x","Addresses": [{"hash": "1","offset": "0001:00000fff"},)j"
        R"j({"hash": "2","symbol": "Past::End","offset": "0001:00001000"}]})j",
        kSections);
    CHECK(edge.Rva(1u) == 0x1fffu);
    CHECK(!edge.Rva(2u, &why) && why.find("past the end") != std::string::npos);
    CHECK(!edge.Rva("Past::End", &why) && why.find("past the end") != std::string::npos);
}

void NamesHashAsTheGameDoes() {
    // FNV-1a 64 test vectors; "" and "None" are the game's empty name.
    CHECK(rtti::Fnv1a64("a") == 0xAF63DC4C8601EC8Cull);
    CHECK(rtti::Name("foobar") == 0x85944171F73967E8ull);
    CHECK(rtti::Name("") == 0 && rtti::Name("None") == 0);
}

void TheCameraFrameConvertsBothWays() {
    // A camera facing REDengine's +Y is the shared frame's yaw 0.
    const float level[4] = {0, 0, 0, 1};
    const uht::Rot r0 = frame::RotFromRed(level);
    CHECK(uht::test::Near(r0.yaw, 0) && uht::test::Near(r0.pitch, 0) && uht::test::Near(r0.roll, 0));
    // A turn about REDengine's up by +30 degrees (right-handed, towards -X: left) is a yaw of -30.
    const double h = 15.0 * 3.14159265358979323846 / 180.0;
    const float left[4] = {0, 0, static_cast<float>(std::sin(h)), static_cast<float>(std::cos(h))};
    CHECK(uht::test::Near(frame::RotFromRed(left).yaw, -30.0, 1e-4));
    // Pitched up about REDengine's right (+X) is pitch up.
    const float up[4] = {static_cast<float>(std::sin(h)), 0, 0, static_cast<float>(std::cos(h))};
    CHECK(uht::test::Near(frame::RotFromRed(up).pitch, 30.0, 1e-4));
    // Round trip through the shared frame on a combined turn.
    const uht::Rot r{12.0, -47.0, 8.0};
    float q[4];
    frame::RotToRed(r, q);
    const uht::Rot back = frame::RotFromRed(q);
    CHECK(uht::test::Near(back.pitch, 12.0, 1e-4) && uht::test::Near(back.yaw, -47.0, 1e-4) && uht::test::Near(back.roll, 8.0, 1e-4));
    // The forward the rotation gives agrees with the yaw: yaw right faces +X (east of +Y).
    float yawRight[4];
    frame::RotToRed({0, 30, 0}, yawRight);
    float f[3];
    frame::Forward(yawRight, f);
    CHECK(uht::test::Near(f[0], 0.5, 1e-5) && uht::test::Near(f[1], std::sqrt(3.0) / 2, 1e-5));
    // Positions: REDengine metres (x right, y forward) to centimetres (x forward, y right).
    const double m[3] = {1.0, 2.0, 3.0};
    const uht::Vec3 v = frame::FromRed(m);
    CHECK(v.x == 200 && v.y == 100 && v.z == 300);
    double back3[3];
    frame::ToRed(v, back3);
    CHECK(back3[0] == 1.0 && back3[1] == 2.0 && back3[2] == 3.0);
}

void PathsParse() {
    const path::Path a = path::Parse("bb.UI_System.IsInMenu");
    CHECK(a.root == path::Path::Root::Blackboard && a.a == "UI_System" && a.b == "IsInMenu" && !a.equals);
    const path::Path b = path::Parse("player_bb.PlayerStateMachine.UpperBody == gamePSMUpperBodyStates.Aim");
    CHECK(b.root == path::Path::Root::PlayerBlackboard && b.b == "UpperBody" && b.equals &&
          b.equals->first == "gamePSMUpperBodyStates" && b.equals->second == "Aim");
    const path::Path c = path::Parse("system.PhotoModeSystem.IsPhotoModeActive()");
    CHECK(c.root == path::Path::Root::System && c.a == "PhotoModeSystem" && c.b == "IsPhotoModeActive");
    CHECK(path::Parse("player.IsDead()").root == path::Path::Root::Player);
    CHECK(uht::test::Throws([] { path::Parse("system.PhotoModeSystem.IsPhotoModeActive"); }));
    CHECK(uht::test::Throws([] { path::Parse("bb.UI_System"); }));
    CHECK(uht::test::Throws([] { path::Parse("pawn.bIsDead"); }));
    CHECK(uht::test::Throws([] { path::Parse("bb.UI_System.IsInMenu == 3"); }));
}

namespace wv = weapon_view;
namespace vr = uht::vr;

wv::Q AboutUp(double deg) {
    const double h = deg * 3.14159265358979323846 / 360.0;
    return {0, 0, std::sin(h), std::cos(h)};
}

bool NearV(const wv::V3& a, const wv::V3& b, double tol = 1e-9) {
    return uht::test::Near(a.x, b.x, tol) && uht::test::Near(a.y, b.y, tol) && uht::test::Near(a.z, b.z, tol);
}
bool NearQ(const wv::Q& a, const wv::Q& b, double tol = 1e-9) {
    return std::fabs(std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) - 1.0) < tol;
}

// Where a direction lands across the view, through a pass of this magnification: tangents times it.
void Screen(const wv::Q& view, const wv::V3& dir, double magnification, double out[2]) {
    const wv::V3 l = wv::Turn(wv::Conj(view), dir);
    out[0] = l.x / l.y * magnification;
    out[1] = l.z / l.y * magnification;
}

void TheMagnificationsAreTheMeasuredOnes() {
    // As cyberpunk-2077-headtracking measured them in game.
    CHECK(uht::test::Near(wv::WorldMagnification(1.0, 0.5, 1.5), 1.25));
    CHECK(uht::test::Near(wv::WorldMagnification(1.0, 1.0, 1.5), 1.5));
    CHECK(uht::test::Near(wv::WorldMagnification(1.0, 0.0, 0.1), 1.0));
    CHECK(uht::test::Near(wv::WeaponMagnification(1.0, 1.5), 1.5));
    CHECK(uht::test::Near(wv::WeaponMagnification(0.5, 1.5), 1.0));
    CHECK(uht::test::Near(wv::WeaponMagnification(1.0, 0.66), 1.0));
    // The weapon value held at 0.1 while the weight ramps reads as no magnification.
    CHECK(uht::test::Near(wv::WeaponMagnification(0.6, 0.1), 1.0));
}

void TheWeaponPassDrawsTheSightsOnTheAim() {
    const wv::V3 eye{10, 20, 1.7};
    const wv::Q clean = wv::Normalized(wv::Mul(AboutUp(40), {std::sin(0.1), 0, 0, std::cos(0.1)}));
    const wv::V3 fwd = wv::Turn(clean, {0, 1, 0});
    // No head pose, or the same zoom in both passes: nothing to turn.
    CHECK(wv::AngleDeg(wv::TurnFor(clean, eye, eye, fwd, 0.4, 0.667)) < 1e-6);
    const wv::Q head = wv::Normalized(wv::Mul(AboutUp(-15), {std::sin(0.05), 0, 0, std::cos(0.05)}));
    const wv::Q drawn = wv::Mul(clean, head);
    CHECK(wv::AngleDeg(wv::TurnFor(drawn, eye, eye, fwd, 0.4, 1.0)) < 1e-6);
    // The head turned and the eye on the sight line (sights locked): the turned
    // sight line through the weapon pass lands where the aim does through the world pass.
    for (const double ratio : {0.667, 1.154}) {
        const wv::Q turn = wv::TurnFor(drawn, eye, eye, fwd, 0.4, ratio);
        CHECK(wv::AngleDeg(turn) > 0.5);
        double aim[2], sights[2];
        Screen(drawn, fwd, 1.5, aim);
        Screen(drawn, wv::Turn(turn, fwd), 1.5 * ratio, sights);
        CHECK(uht::test::Near(aim[0], sights[0], 1e-9) && uht::test::Near(aim[1], sights[1], 1e-9));
    }
    // The eye leaned off the sight line (free look): the sight line's point at
    // the weapon's depth, seen from the leaned eye, lands where the world pass puts it.
    const wv::V3 leaned = wv::Add(eye, wv::Turn(clean, {0.15, -0.05, 0.03}));
    const double depth = 0.4;
    const wv::Q turn = wv::TurnFor(drawn, leaned, eye, fwd, depth, 0.667);
    const wv::V3 point = wv::Add(eye, wv::Scale(fwd, depth));
    const wv::V3 seen = wv::Sub(point, leaned);
    double world[2], weapon[2];
    Screen(drawn, seen, 1.5, world);
    Screen(drawn, wv::Turn(turn, seen), 1.5 * 0.667, weapon);
    CHECK(uht::test::Near(world[0], weapon[0], 1e-9) && uht::test::Near(world[1], weapon[1], 1e-9));
}

void TheRigTurnsAndTheCameraStays() {
    // A frame from its axes and back.
    const wv::Q q = wv::Normalized({0.3, -0.2, 0.6, 0.7});
    CHECK(NearQ(wv::FromAxes(wv::Turn(q, {1, 0, 0}), wv::Turn(q, {0, 1, 0}), wv::Turn(q, {0, 0, 1})), q, 1e-12));
    const wv::Q flip = wv::Normalized({0.0, 0.0, 1.0, 0.01});
    CHECK(NearQ(wv::FromAxes(wv::Turn(flip, {1, 0, 0}), wv::Turn(flip, {0, 1, 0}), wv::Turn(flip, {0, 0, 1})), flip, 1e-12));

    for (const wv::Q& nearHalf : {wv::Normalized({1.0, 0.02, 0.0, 0.01}), wv::Normalized({0.02, 1.0, 0.0, 0.01})})
        CHECK(NearQ(wv::FromAxes(wv::Turn(nearHalf, {1, 0, 0}), wv::Turn(nearHalf, {0, 1, 0}), wv::Turn(nearHalf, {0, 0, 1})), nearHalf, 1e-12));

    const wv::Xf parent{AboutUp(70), {100, -50, 3}};
    const wv::Xf rigLocal{wv::Normalized({0, 0, 0.01, 1}), {0.02, 0, 0}};
    const wv::Xf camParentInRig{wv::Normalized({0.1, 0, 0.02, 1}), {0, 0.05, 1.6}};
    const wv::Xf camLocal{wv::Normalized({0, 0.01, 0, 1}), {0, 0, 0.01}};
    const wv::Xf rig = wv::Compose(parent, rigLocal);
    const wv::Xf camera = wv::Compose(wv::Compose(rig, camParentInRig), camLocal);
    const wv::Q turn = AboutUp(4.0);
    const wv::V3 pivot = wv::Add(camera.pos, {0.1, 0, 0});
    const wv::Placement p = wv::Place(parent, rigLocal, camParentInRig, camLocal, turn, pivot);
    const wv::Xf rigAfter = wv::Compose(parent, p.rigLocal);
    const wv::Xf camAfter = wv::Compose(wv::Compose(rigAfter, camParentInRig), p.cameraLocal);
    // The camera's world transform is where the game put it.
    CHECK(NearQ(camAfter.rot, camera.rot) && NearV(camAfter.pos, camera.pos));
    // The rig, and so what hangs off it, turned about the pivot.
    CHECK(NearQ(rigAfter.rot, wv::Mul(turn, rig.rot)));
    CHECK(NearV(rigAfter.pos, wv::Add(pivot, wv::Turn(turn, wv::Sub(rig.pos, pivot)))));
    const wv::V3 muzzle = wv::Add(rig.pos, wv::Turn(rig.rot, {0.1, 2.0, 1.5}));
    const wv::V3 muzzleAfter = wv::Add(rigAfter.pos, wv::Turn(rigAfter.rot, {0.1, 2.0, 1.5}));
    CHECK(NearV(muzzleAfter, wv::Add(pivot, wv::Turn(turn, wv::Sub(muzzle, pivot)))));
    // The frames read back from what the game reports, with last frame's turn
    // still on the rig and its counter on the camera, are the ones the game keeps.
    const wv::Xf rigTurnedWorld = wv::Compose(parent, p.rigLocal);
    const wv::Xf camTurnedWorld = wv::Compose(wv::Compose(rigTurnedWorld, camParentInRig), p.cameraLocal);
    const wv::Frames f = wv::FramesOf(rigTurnedWorld, p.rigLocal, camTurnedWorld, p.cameraLocal);
    CHECK(NearQ(f.rigParent.rot, parent.rot) && NearV(f.rigParent.pos, parent.pos, 1e-9));
    CHECK(NearQ(f.cameraParentInRig.rot, camParentInRig.rot) && NearV(f.cameraParentInRig.pos, camParentInRig.pos, 1e-9));
    // No turn writes back what the game keeps.
    const wv::Placement none = wv::Place(parent, rigLocal, camParentInRig, camLocal, {0, 0, 0, 1}, pivot);
    CHECK(NearQ(none.rigLocal.rot, rigLocal.rot) && NearV(none.rigLocal.pos, rigLocal.pos));
    CHECK(NearQ(none.cameraLocal.rot, camLocal.rot) && NearV(none.cameraLocal.pos, camLocal.pos));
}

bool Reads(value::Type t, std::initializer_list<std::uint8_t> bytes, double expected) {
    std::uint8_t b[8] = {};
    std::copy(bytes.begin(), bytes.end(), b);
    double out = 0;
    std::string why;
    return value::Decode(t, b, out, why) && out == expected && why.empty();
}

void ValuesReadAsNumbers() {
    using value::Kind;
    CHECK(Reads({Kind::Bool, 1}, {0}, 0.0) && Reads({Kind::Bool, 1}, {2}, 1.0));
    CHECK(Reads({Kind::Signed, 1}, {0xFF}, -1.0) && Reads({Kind::Signed, 2}, {0xFE, 0xFF}, -2.0));
    CHECK(Reads({Kind::Signed, 4}, {0x00, 0x00, 0x00, 0x80}, -2147483648.0) && Reads({Kind::Signed, 4}, {0x07}, 7.0));
    CHECK(Reads({Kind::Signed, 8}, {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, -1.0));
    CHECK(Reads({Kind::Unsigned, 1}, {0xFF}, 255.0) && Reads({Kind::Unsigned, 4}, {0xFF, 0xFF, 0xFF, 0xFF}, 4294967295.0));
    // Bytes past a value's width are not read.
    CHECK(Reads({Kind::Unsigned, 2}, {0x01, 0x02, 0xFF, 0xFF}, 0x0201));
    CHECK(Reads({Kind::Float, 4}, {0x00, 0x00, 0xC0, 0x3F}, 1.5));
    CHECK(Reads({Kind::Double, 8}, {0, 0, 0, 0, 0, 0, 0x02, 0x40}, 2.25));
    CHECK(Reads({Kind::Enum, 4}, {0xFD, 0xFF, 0xFF, 0xFF}, -3.0) && Reads({Kind::Enum, 1}, {0x80}, -128.0));
    std::uint8_t b[8] = {};
    double out = 0;
    std::string why;
    CHECK(!value::Decode({Kind::Enum, 3}, b, out, why) && why == "it reads an enum 3 bytes wide");
    why.clear();
    CHECK(!value::Decode({}, b, out, why) && why == "it reads a value of a type that is not a number");
}

void TheDrawnFovIsTheSettingThroughTheZoom() {
    CHECK(value::DrawnFovDeg(0.5f, 0, 1) == 0 && value::DrawnFovDeg(179.0f, 0, 1) == 0);
    CHECK(uht::test::Near(value::DrawnFovDeg(51.0f, 0, 1.0f), 51.0, 1e-9));
    // The override's magnification wins over the plain zoom.
    const double halfTan = std::tan(25.5 * 3.14159265358979323846 / 180.0);
    CHECK(uht::test::Near(value::DrawnFovDeg(51.0f, 2.0, 1.0f), 2.0 * std::atan(halfTan / 2.0) * 180.0 / 3.14159265358979323846, 1e-9));
    CHECK(uht::test::Near(value::DrawnFovDeg(51.0f, 0, 1.5f), 2.0 * std::atan(halfTan / 1.5) * 180.0 / 3.14159265358979323846, 1e-6));
    // Never drawn wider than the setting.
    CHECK(uht::test::Near(value::DrawnFovDeg(51.0f, 0.5, 1.0f), 51.0, 1e-9));
    CHECK(uht::test::Near(value::DrawnFovDeg(51.0f, 0, 0.5f), 51.0, 1e-9));
}

void TheCrosshairMarginIsTheAimPointOnScreen() {
    namespace place = crosshair_place;
    const float level[4] = {0, 0, 0, 1};
    const double eye[3] = {0, 0, 0};
    float left = -1, top = -1;
    const float ahead[3] = {0, 10, 0};
    CHECK(place::MarginFor(level, eye, ahead, 60.0, 1920, 1080, 2.0f, left, top) && left == 0 && top == 0);
    // Right of the view is a positive left margin, above it a negative top one;
    // at an inverse UI scale of 2 a margin unit is a pixel.
    const double tanV = std::tan(30.0 * 3.14159265358979 / 180.0), tanH = tanV * 1920.0 / 1080.0;
    const float right[3] = {1, 10, 0}, up[3] = {0, 10, 1};
    CHECK(place::MarginFor(level, eye, right, 60.0, 1920, 1080, 2.0f, left, top));
    CHECK(uht::test::Near(left, 0.1 / tanH * 960.0, 1e-3) && top == 0);
    CHECK(place::MarginFor(level, eye, up, 60.0, 1920, 1080, 2.0f, left, top));
    CHECK(left == 0 && uht::test::Near(top, -0.1 / tanV * 540.0, 1e-3));
    // Through a drawn view turned 30 degrees left, a point straight ahead of
    // the clean view is right of centre.
    const double h = 15.0 * 3.14159265358979323846 / 180.0;
    const float turned[4] = {0, 0, static_cast<float>(std::sin(h)), static_cast<float>(std::cos(h))};
    CHECK(place::MarginFor(turned, eye, ahead, 60.0, 1920, 1080, 2.0f, left, top));
    CHECK(uht::test::Near(left, std::tan(30.0 * 3.14159265358979323846 / 180.0) / tanH * 960.0, 1e-2));
    // The eye moved: the point is measured from it.
    const double leaned[3] = {1, 0, 0};
    CHECK(place::MarginFor(level, leaned, right, 60.0, 1920, 1080, 2.0f, left, top) && uht::test::Near(left, 0, 1e-6));
    // Behind the view, or at the eye, it is left where it was.
    const float behind[3] = {0, -10, 0}, atEye[3] = {0, 0.05f, 0};
    left = top = 7;
    CHECK(!place::MarginFor(level, eye, behind, 60.0, 1920, 1080, 2.0f, left, top) && left == 7 && top == 7);
    CHECK(!place::MarginFor(level, eye, atEye, 60.0, 1920, 1080, 2.0f, left, top));
}

void TheMarginGateLeavesTheEnginesMovesAlone() {
    crosshair_place::MarginGate g;
    const float rest[2] = {0, 0}, off[2] = {50, 20};
    CHECK(!g.EverWrote() && !g.HoldsOurs(rest));
    // A root never written is claimed, wherever it is.
    CHECK(g.Admits(off, 100, 0, 1000));
    g.Wrote(100, 0);
    const float ours[2] = {100.5f, 0};
    CHECK(g.EverWrote() && g.HoldsOurs(ours) && g.Admits(ours, 110, 0, 1010));
    // The engine moved it off rest: left to it until it has held still 150 ms.
    CHECK(!g.Admits(off, 110, 0, 1020));
    CHECK(!g.Admits(off, 110, 0, 1169));
    CHECK(g.Admits(off, 110, 0, 1170));
    // Moving again starts the wait again.
    const float moved[2] = {60, 20};
    CHECK(!g.Admits(moved, 110, 0, 1180));
    // Already where this would put it: ours, whoever wrote it.
    CHECK(g.Admits(moved, 60.5f, 20, 1181));
    // Back near rest it is ours again, and a later move off it waits afresh.
    const float nearRest[2] = {7.9f, -7.9f};
    CHECK(g.Admits(nearRest, 110, 0, 1190));
    CHECK(!g.Admits(moved, 110, 0, 1200) && !g.Admits(moved, 110, 0, 1349) && g.Admits(moved, 110, 0, 1350));
    const float elsewhere[2] = {101.5f, 0};
    CHECK(!g.HoldsOurs(elsewhere));
}

void AnAimPointBehindTheViewSendsTheCrosshairOffScreen() {
    namespace place = crosshair_place;
    const float last[2] = {30, -40};
    float left = 0, top = 0;
    CHECK(place::OffScreen(last, 1000, left, top));
    CHECK(uht::test::Near(left, 600, 1e-3) && uht::test::Near(top, -800, 1e-3));
    // A crosshair at the centre has no direction to leave by.
    const float centre[2] = {0, 0};
    left = top = 7;
    CHECK(!place::OffScreen(centre, 1000, left, top) && left == 7 && top == 7);
}

void TheMarkersAreInPixelsAndTheCarBracketsInDoubleUnits() {
    namespace place = crosshair_place;
    // At an inverse UI scale of 2 (1920x1080) a margin unit is a pixel; at 1.5
    // (2560x1440) a unit is 1.33 pixels.
    CHECK(uht::test::Near(place::MarginToPixels(100, 2.0f), 100, 1e-4));
    CHECK(uht::test::Near(place::MarginToPixels(75, 1.5f), 100, 1e-4));
    CHECK(place::kBracketScale == 2.0f);
}

void ACarBracketOnALockedTargetTakesNoneOfTheCrosshairsMove() {
    namespace place = crosshair_place;
    float m[2];
    // Nothing locked: on the aim point, at twice the crosshair's margin.
    const float unlocked[2] = {0, 0};
    place::BracketMargin(unlocked, -168.1f, -12.4f, m);
    CHECK(uht::test::Near(m[0], -336.2, 1e-3) && uht::test::Near(m[1], -24.8, 1e-3));
    // Locked: the game has it on the target already, wherever the head is.
    const float locked[2] = {1016.9f, 148.0f};
    place::BracketMargin(locked, 237.6f, -0.8f, m);
    CHECK(m[0] == 0 && m[1] == 0);
    // A target level with the view, or straight ahead, is still locked.
    const float level[2] = {451.8f, 0}, ahead[2] = {0, 145.3f};
    place::BracketMargin(level, 237.6f, -0.8f, m);
    CHECK(m[0] == 0 && m[1] == 0);
    place::BracketMargin(ahead, 237.6f, -0.8f, m);
    CHECK(m[0] == 0 && m[1] == 0);
    // The gate lets a lock, and its end, through on the frame each comes.
    place::MarginGate gate;
    float held[2] = {0, 0};
    std::uint64_t now = 1000;
    for (const float* t : {unlocked, locked, unlocked, locked}) {
        place::BracketMargin(t, -211.4f, -10.5f, m);
        CHECK(gate.Admits(held, m[0], m[1], now));
        gate.Wrote(m[0], m[1]);
        held[0] = m[0], held[1] = m[1];
        now += 10;
    }
}

void AMountedWeaponsLockMarkerStaysOnItsTarget() {
    namespace place = crosshair_place;
    // 1920x1080 at an inverse UI scale of 2. The script puts the marker at the
    // target's place on the drawn picture, in units of the 3840x2160 layout, and
    // two nested roots each hold the crosshair's margin. `unit`: how far a unit
    // of margin moves a widget placed as these are.
    const double eye[3] = {0, 0, 0};
    const float target[3] = {6, 40, 2}, aim[3] = {0, 100, 0};
    const int canvas = 0;
    const place::Placement centred{&canvas, 4, 0, 0};
    for (const float unit : {1.0f, 2.0f}) {
        place::MarkerMargin marker;
        float held[2] = {12, -5};  // what the layout gives it
        for (const double yawDeg : {0.0, 25.0, -25.0, 10.0}) {
            const double half = yawDeg * 0.5 * 3.14159265358979 / 180.0;
            const float drawn[4] = {0, 0, static_cast<float>(std::sin(half)), static_cast<float>(std::cos(half))};
            float left, top, x, y, out[2];
            CHECK(place::MarginFor(drawn, eye, aim, 60, 1920, 1080, 2, left, top));
            CHECK(place::MarginFor(drawn, eye, target, 60, 1920, 1080, 2, x, y));
            const float translation[2] = {x * 2, y * 2};
            // The second root's margin was bounded by its layout.
            const float landed = left * 0.75f;
            const std::optional<place::Shove> shove =
                place::MarkerShove(centred, {{{left, top}, centred}, {{landed, top}, centred}}, translation);
            CHECK(shove.has_value());
            if (!shove) return;
            marker.For(held, *shove, out);
            // Roots, margin and translation together: the target, off by the layout's own margin.
            CHECK(uht::test::Near(unit * (left + landed + out[0]) + translation[0], translation[0] + unit * 12, 1e-2));
            CHECK(uht::test::Near(unit * (2 * top + out[1]) + translation[1], translation[1] - unit * 5, 1e-2));
            held[0] = out[0], held[1] = out[1];
            marker.Wrote(held);
            CHECK(marker.HoldsOurs(held) && marker.Rest()[0] == 12 && marker.Rest()[1] == -5);
        }
    }
    // Under no moved root there is nothing to take off it.
    const float on[2] = {40, 0}, off[2] = {0, 0};
    const std::optional<place::Shove> none = place::MarkerShove(centred, {}, on);
    CHECK(none && none->left == 0 && none->top == 0);
    // A margin the game wrote since is the one kept, and comes back.
    place::MarkerMargin marker;
    const float games[2] = {90, 30};
    float out[2];
    marker.For(games, {300, 40}, out);
    CHECK(out[0] == -210 && out[1] == -10);
    marker.Wrote(out);
    marker.For(out, {}, out);
    CHECK(out[0] == 90 && out[1] == 30);
    // Not put on a target yet, it is part of the crosshair and goes with it.
    const std::optional<place::Shove> rides = place::MarkerShove(centred, {{{300, 40}, centred}}, off);
    CHECK(rides && rides->left == 0 && rides->top == 0);
}

void AMarkerPlacedUnlikeTheCrosshairsRootIsLeftAlone() {
    namespace place = crosshair_place;
    const int canvas = 0, panel = 0;
    const place::Placement centred{&canvas, 4, 0, 0};
    const float on[2] = {40, 0};
    const auto known = [&](const place::Placement& marker, const place::Placement& root) {
        return place::MarkerShove(marker, {{{300, 40}, centred}, {{300, 40}, root}}, on).has_value();
    };
    CHECK(known(centred, centred));
    CHECK(!known(centred, {&canvas, 0, 0, 0}));
    CHECK(!known(centred, {&panel, 4, 0, 0}));
    CHECK(!known(centred, {&canvas, 4, 1, 0}));
    CHECK(!known(centred, {&canvas, 4, 0, 1}));
    // Stretched alike, the margin sizes both.
    const place::Placement fill{&canvas, 15, 0, 0};
    CHECK(!place::MarkerShove(fill, {{{300, 40}, fill}}, on));
}

void AReticleItsGunHasNoTargetForGoesWithTheCrosshair() {
    namespace place = crosshair_place;
    place::TargetHold hold;
    const auto forward = [](double deg, float out[3]) {
        out[0] = static_cast<float>(std::sin(deg * 3.14159265358979 / 180.0));
        out[1] = static_cast<float>(std::cos(deg * 3.14159265358979 / 180.0));
        out[2] = 0;
    };
    float f[3];
    // On a target it moves with the drawn view, and the whole shove comes off.
    for (int i = 0; i <= 20; ++i) {
        forward(i, f);
        const float t[2] = {100.0f + 20 * i, 10};
        CHECK(hold.See(t, f, {10.0f * i, 1}).left == 10.0f * i);
    }
    // Held still, however long, it is still on it.
    const float t[2] = {500, 10};
    for (int i = 0; i < 1000; ++i) CHECK(hold.See(t, f, {200, 1}).left == 200);
    // Left where it was while the view turns back, it keeps the shove it had
    // there: from then on it goes as far as the crosshair does.
    place::Shove s;
    for (int i = 0; i <= place::TargetHold::kStaleTurns; ++i) {
        forward(20 - i, f);
        s = hold.See(t, f, {200 - 10.0f * i, 0});
    }
    CHECK(s.left == 200 && s.top == 1);
    // A slow turn counts as well.
    place::TargetHold slow;
    for (int i = 0; i < 2000; ++i) {
        forward(i * 0.01, f);
        s = slow.See(t, f, {static_cast<float>(i), 0});
    }
    CHECK(s.left == 0);
    // On a target again at once.
    const float next[2] = {-300, 10};
    CHECK(hold.See(next, f, {90, 2}).left == 90);
}

// As final.redscripts has them, less the m_ of the scripts' own fields.
void TheMountedWeaponsMarkersAreTheScriptsOwn() {
    namespace place = crosshair_place;
    CHECK(std::size(place::kMounted) == 2);
    CHECK(place::kMounted[0].controller == std::string("gameuiDriverCombatMountedMissileLauncherCrosshairGameController"));
    CHECK(place::kMounted[0].markers[0] == std::string("lockingAnimationWidget") && !place::kMounted[0].markers[1]);
    CHECK(place::kMounted[1].controller == std::string("gameuiDriverCombatMountedPowerWeaponCrosshairGameController"));
    CHECK(place::kMounted[1].markers[0] == std::string("reticleLeft") && place::kMounted[1].markers[1] == std::string("reticleRight"));
}

void TheSmartBracketsChannelIsTheOneTheEngineDoesNotMove() {
    namespace place = crosshair_place;
    const float rest[2] = {0, 0};
    const float moved[2] = {40, 10};
    place::ChannelProbe probe;
    CHECK(probe.See(0, rest, rest) == place::Channel::Unknown);
    CHECK(probe.See(0, rest, rest) == place::Channel::Unknown);
    // The engine moves the margin: the translation is ours.
    CHECK(probe.See(0, moved, rest) == place::Channel::Translation);
    probe.Clear();
    CHECK(probe.See(1, rest, rest) == place::Channel::Unknown);
    // The engine moves the translation: the margin is ours.
    CHECK(probe.See(1, rest, moved) == place::Channel::Margin);
    // Under a unit is not a move.
    place::ChannelProbe still;
    const float nudged[2] = {0.9f, -0.9f};
    CHECK(still.See(0, rest, rest) == place::Channel::Unknown);
    CHECK(still.See(0, nudged, nudged) == place::Channel::Unknown);
}

// A kind switch shaped like rtti::IType::GetERTTITypeString, assembled by hand
// at RVA 0x1000. Each case loads its own name: kind 0 at 0x5020, 1 at 0x5000,
// 2 at 0x5010, 3 at 0x5040, anything else at 0x5030.
std::vector<std::uint8_t> KindSwitchCode() {
    std::vector<std::uint8_t> c = {
        0x40, 0x53,                    // 0   push rbx
        0x48, 0x83, 0xEC, 0x20,        // 2   sub rsp, 20h
        0x48, 0x8B, 0x01,              // 6   mov rax, [rcx]
        0x48, 0x8B, 0xDA,              // 9   mov rbx, rdx
        0xFF, 0x50, 0x20,              // 12  call [rax + 20h]
        0x0F, 0xB6, 0xC8,              // 15  movzx ecx, al
        0x83, 0xF9, 0x02,              // 18  cmp ecx, 2
        0x77, 33,                      // 21  ja 56
        0x74, 13,                      // 23  je 38
        0x84, 0xC0,                    // 25  test al, al
        0x74, 18,                      // 27  je 47
        0x48, 0x8D, 0x15, 0, 0, 0, 0,  // 29  lea rdx, [kind 1's name]
        0xEB, 39,                      // 36  jmp 77
        0x48, 0x8D, 0x15, 0, 0, 0, 0,  // 38  lea rdx, [kind 2's name]
        0xEB, 30,                      // 45  jmp 77
        0x48, 0x8D, 0x15, 0, 0, 0, 0,  // 47  lea rdx, [kind 0's name]
        0xEB, 21,                      // 54  jmp 77
        0x83, 0xE9, 0x03,              // 56  sub ecx, 3
        0x74, 9,                       // 59  je 70
        0x48, 0x8D, 0x15, 0, 0, 0, 0,  // 61  lea rdx, [the unhandled name]
        0xEB, 7,                       // 68  jmp 77
        0x48, 0x8D, 0x15, 0, 0, 0, 0,  // 70  lea rdx, [kind 3's name]
        0xC3,                          // 77  ret
    };
    const auto name = [&c](std::size_t lea, std::uint32_t target) {
        const std::int32_t disp = static_cast<std::int32_t>(target - (0x1000 + lea + 7));
        std::memcpy(c.data() + lea + 3, &disp, sizeof disp);
    };
    name(29, 0x5000), name(38, 0x5010), name(47, 0x5020), name(61, 0x5030), name(70, 0x5040);
    return c;
}

// The same names reached through the long jumps, the unsigned below and
// at-or-below conditions and test ecx, ecx.
std::vector<std::uint8_t> LongKindSwitchCode() {
    std::vector<std::uint8_t> c = {
        0x48, 0x8B, 0x01,                    // 0   mov rax, [rcx]
        0xFF, 0x90, 0x20, 0, 0, 0,           // 3   call [rax + 20h]
        0x0F, 0xB6, 0xC8,                    // 9   movzx ecx, al
        0x83, 0xF9, 0x04,                    // 12  cmp ecx, 4
        0x0F, 0x83, 58, 0, 0, 0,             // 15  jae 79
        0x83, 0xF9, 0x02,                    // 21  cmp ecx, 2
        0x72, 18,                            // 24  jb 44
        0x0F, 0x86, 38, 0, 0, 0,             // 26  jbe 70
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 32  lea rdx, [kind 3's name]
        0xE9, 42, 0, 0, 0,                   // 39  jmp 86
        0x85, 0xC9,                          // 44  test ecx, ecx
        0x0F, 0x85, 9, 0, 0, 0,              // 46  jne 61
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 52  lea rdx, [kind 0's name]
        0xEB, 25,                            // 59  jmp 86
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 61  lea rdx, [kind 1's name]
        0xEB, 16,                            // 68  jmp 86
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 70  lea rdx, [kind 2's name]
        0xEB, 7,                             // 77  jmp 86
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 79  lea rdx, [the unhandled name]
        0xC3,                                // 86  ret
    };
    const auto name = [&c](std::size_t lea, std::uint32_t target) {
        const std::int32_t disp = static_cast<std::int32_t>(target - (0x1000 + lea + 7));
        std::memcpy(c.data() + lea + 3, &disp, sizeof disp);
    };
    name(32, 0x5040), name(52, 0x5020), name(61, 0x5000), name(70, 0x5010), name(79, 0x5030);
    return c;
}

void TheKindSwitchSaysWhichKindEachNameIs() {
    const std::vector<std::uint8_t> wide = LongKindSwitchCode();
    const kind_switch::KindSwitch l = kind_switch::Read(wide.data(), wide.size(), 0x1000);
    CHECK(l.slot == 0x20);
    CHECK(l.names.at(0) == 0x5020 && l.names.at(1) == 0x5000 && l.names.at(2) == 0x5010 && l.names.at(3) == 0x5040);
    CHECK(l.names.at(4) == 0x5030 && l.names.at(255) == 0x5030);

    const std::vector<std::uint8_t> code = KindSwitchCode();
    const kind_switch::KindSwitch k = kind_switch::Read(code.data(), code.size(), 0x1000);
    CHECK(k.slot == 0x20);
    CHECK(k.names.size() == 256);
    CHECK(k.names.at(0) == 0x5020 && k.names.at(1) == 0x5000 && k.names.at(2) == 0x5010 && k.names.at(3) == 0x5040);
    CHECK(k.names.at(4) == 0x5030 && k.names.at(255) == 0x5030);

    const auto refused = [](const std::vector<std::uint8_t>& c, const char* why) {
        try {
            kind_switch::Read(c.data(), c.size(), 0x1000);
        } catch (const std::runtime_error& e) {
            return std::string(e.what()).find(why) != std::string::npos;
        }
        return false;
    };
    std::vector<std::uint8_t> narrow = code;
    narrow[15] = 0x90, narrow[16] = 0x90, narrow[17] = 0x90;
    CHECK(refused(narrow, "branches at 0x1015 on something other than the kind"));
    std::vector<std::uint8_t> direct = code;
    direct[6] = 0x90, direct[7] = 0x90, direct[8] = 0x90;
    CHECK(refused(direct, "no call through the type's vtable"));
    std::vector<std::uint8_t> strange = code;
    strange[25] = 0x31, strange[26] = 0xC9;  // xor ecx, ecx
    CHECK(refused(strange, "branches at 0x101B on something other than the kind"));
    std::vector<std::uint8_t> away = code;
    away[22] = 0x70;  // ja past the end
    CHECK(refused(away, "jumps out of its function"));
}


bool RefusedWith(const std::function<void()>& f, const char* why) {
    try {
        f();
    } catch (const std::runtime_error& e) {
        if (std::string(e.what()).find(why) != std::string::npos) return true;
        std::printf("  refused with: %s\n", e.what());
        return false;
    }
    return false;
}

// The same names picked through a jump table, as the build linked at 6B0DCF48
// does: the kind widened into eax, bounded with ja, and indexed into a table of
// case RVAs read against the image base (lea rdx, [rip - here]). Each case
// leaves its name in rdx, some set its length in r8d first, and all meet at the
// call that builds the string.
std::vector<std::uint8_t> TableKindSwitchCode() {
    std::vector<std::uint8_t> c = {
        0x48, 0x8B, 0x01,                    // 0   mov rax, [rcx]
        0x48, 0x8B, 0xDA,                    // 3   mov rbx, rdx
        0xFF, 0x50, 0x20,                    // 6   call [rax + 20h]
        0x0F, 0xB6, 0xC0,                    // 9   movzx eax, al
        0x83, 0xF8, 0x03,                    // 12  cmp eax, 3
        0x77, 61,                            // 15  ja 78
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 17  lea rdx, [the image base]
        0x8B, 0x8C, 0x82, 0, 0, 0, 0,        // 24  mov ecx, [rdx + rax*4 + table]
        0x48, 0x03, 0xCA,                    // 31  add rcx, rdx
        0xFF, 0xE1,                          // 34  jmp rcx
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 36  lea rdx, [kind 0's name]
        0xEB, 46,                            // 43  jmp 91
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 45  lea rdx, [kind 1's name]
        0xEB, 37,                            // 52  jmp 91
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 54  lea rdx, [kind 2's name]
        0xEB, 28,                            // 61  jmp 91
        0x41, 0xB8, 0x07, 0, 0, 0,           // 63  mov r8d, 7
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 69  lea rdx, [kind 3's name]
        0xEB, 13,                            // 76  jmp 91
        0x41, 0xB8, 0x0E, 0, 0, 0,           // 78  mov r8d, 0Eh
        0x48, 0x8D, 0x15, 0, 0, 0, 0,        // 84  lea rdx, [the unhandled name]
        0x33, 0xC0,                          // 91  xor eax, eax
        0x48, 0x8B, 0xCB,                    // 93  mov rcx, rbx
        0x88, 0x03,                          // 96  mov [rbx], al
        0xE8, 0, 0, 0, 0,                    // 98  call the string's builder
        0xC3,                                // 103 ret
    };
    const std::uint32_t table = 0x1000 + static_cast<std::uint32_t>(c.size());
    for (const std::uint32_t at : {36u, 45u, 54u, 63u}) {
        const std::uint32_t rva = 0x1000 + at;
        c.insert(c.end(), reinterpret_cast<const std::uint8_t*>(&rva), reinterpret_cast<const std::uint8_t*>(&rva) + 4);
    }
    const auto lea = [&c](std::size_t at, std::uint32_t target) {
        const std::int32_t disp = static_cast<std::int32_t>(target - (0x1000 + at + 7));
        std::memcpy(c.data() + at + 3, &disp, sizeof disp);
    };
    lea(17, 0);
    std::memcpy(c.data() + 27, &table, sizeof table);
    lea(36, 0x5020), lea(45, 0x5000), lea(54, 0x5010), lea(69, 0x5040), lea(84, 0x5030);
    return c;
}

void TheKindSwitchReadsAJumpTable() {
    const std::vector<std::uint8_t> c = TableKindSwitchCode();
    const kind_switch::KindSwitch k = kind_switch::Read(c.data(), c.size(), 0x1000);
    CHECK(k.slot == 0x20);
    CHECK(k.names.at(0) == 0x5020 && k.names.at(1) == 0x5000 && k.names.at(2) == 0x5010 && k.names.at(3) == 0x5040);
    CHECK(k.names.at(4) == 0x5030 && k.names.at(255) == 0x5030);
    // The table is not in the code it was given.
    CHECK(RefusedWith([&] { kind_switch::Read(c.data(), 104, 0x1000); }, "reads a table outside the code it was given"));
}

void ThreeByteOpcodesDecode() {
    const std::uint8_t dpps[] = {0x66, 0x0F, 0x3A, 0x40, 0xC6, 0x7F};
    const image::Insn a = image::Decode(dpps, 0x1000);
    CHECK(!a.error && a.len == 6 && a.op == 0x0F3A40 && a.opsize && a.mod == 3 && a.reg == 0 && a.rm == 6 && a.imm == 0x7F);
    const std::uint8_t pshufb[] = {0x66, 0x41, 0x0F, 0x38, 0x00, 0x04, 0x24};
    const image::Insn b = image::Decode(pshufb, 0x1000);
    CHECK(!b.error && b.len == 7 && b.op == 0x0F3800 && b.base == 12 && b.index < 0);
    const std::uint8_t rip[] = {0x66, 0x44, 0x0F, 0x3A, 0x40, 0x0D, 0x10, 0, 0, 0, 0x7F};
    const image::Insn c = image::Decode(rip, 0x1000);
    CHECK(!c.error && c.len == 11 && c.ripRelative && c.reg == 9 && c.target == 0x1000 + 11 + 0x10 && c.imm == 0x7F);
}

// A PE image laid out in memory as the loader lays one out: .text from 0x1000
// with whatever code a test puts there, and an exception directory of the
// chunks it names, a chunk chained to its function's entry when it has a parent.
class FakeImage {
public:
    static constexpr std::uint32_t kText = 0x1000, kTextSize = 0x5000, kPdata = 0x6000, kUnwind = 0x7000, kSize = 0x9000;

    FakeImage() : mem_(kSize, 0) { std::fill(mem_.begin() + kText, mem_.begin() + kText + kTextSize, std::uint8_t{0xCC}); }

    void Code(std::uint32_t rva, const std::vector<std::uint8_t>& bytes) { std::copy(bytes.begin(), bytes.end(), mem_.begin() + rva); }
    void Rel32(std::uint32_t at, std::uint32_t target) {
        const std::int32_t rel = static_cast<std::int32_t>(target - (at + 4));
        std::memcpy(mem_.data() + at, &rel, 4);
    }
    void Chunk(std::uint32_t begin, std::uint32_t end, std::uint32_t parent = 0) { chunks_.push_back({begin, end, parent}); }

    image::Image Make() {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(mem_.data());
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x40;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(mem_.data() + 0x40);
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt->FileHeader.NumberOfSections = 1;
        nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt->OptionalHeader.SizeOfImage = kSize;
        nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
        IMAGE_SECTION_HEADER* text = IMAGE_FIRST_SECTION(nt);
        std::memcpy(text->Name, ".text", 5);
        text->VirtualAddress = kText;
        text->Misc.VirtualSize = kTextSize;
        std::sort(chunks_.begin(), chunks_.end(), [](const auto& a, const auto& b) { return a.begin < b.begin; });
        auto* pdata = reinterpret_cast<std::uint32_t*>(mem_.data() + kPdata);
        for (std::size_t i = 0; i < chunks_.size(); ++i) {
            const std::uint32_t unwind = kUnwind + static_cast<std::uint32_t>(i) * 16;
            pdata[i * 3] = chunks_[i].begin, pdata[i * 3 + 1] = chunks_[i].end, pdata[i * 3 + 2] = unwind;
            mem_[unwind] = static_cast<std::uint8_t>(1 | (chunks_[i].parent ? 0x4 << 3 : 0));
            if (chunks_[i].parent) std::memcpy(mem_.data() + unwind + 4, &chunks_[i].parent, 4);
        }
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION] = {kPdata, static_cast<DWORD>(chunks_.size() * 12)};
        return image::Image(mem_.data());
    }

private:
    struct ChunkAt {
        std::uint32_t begin, end, parent;
    };
    std::vector<std::uint8_t> mem_;
    std::vector<ChunkAt> chunks_;
};


// The property value pointer as both builds compile it: bt on the flags, and
// shr then test, with the instance and the property copied to other registers.
void ThePropertyValuePointerIsReadByWhatItDoes() {
    const std::vector<std::uint8_t> bt = {
        0x40, 0x57, 0x48, 0x83, 0xEC, 0x20,  // push rdi; sub rsp, 20h
        0x8B, 0x41, 0x28,                    // mov eax, [rcx + 28h]
        0x48, 0x8B, 0xFA,                    // mov rdi, rdx
        0x48, 0x0F, 0xBA, 0xE0, 0x15,        // bt rax, 15h
        0x73, 0x09,                          // jae
        0x48, 0x83, 0x7A, 0x38, 0x00,        // cmp qword [rdx + 38h], 0
        0x48, 0x8B, 0x7F, 0x38,              // mov rdi, [rdi + 38h]
        0x8B, 0x41, 0x20,                    // mov eax, [rcx + 20h]
        0x48, 0x03, 0xC7,                    // add rax, rdi
        0x48, 0x83, 0xC4, 0x20, 0x5F, 0xC3,  // add rsp, 20h; pop rdi; ret
    };
    std::vector<std::uint8_t> shr = {
        0x40, 0x55, 0x48, 0x83, 0xEC, 0x20,  // push rbp; sub rsp, 20h
        0x8B, 0x41, 0x28,                    // mov eax, [rcx + 28h]
        0x48, 0x8B, 0xDA,                    // mov rbx, rdx
        0x48, 0xC1, 0xE8, 0x15,              // shr rax, 15h
        0x48, 0x8B, 0xE9,                    // mov rbp, rcx
        0xA8, 0x01,                          // test al, 1
        0x74, 0x09,                          // je
        0x48, 0x83, 0x7A, 0x38, 0x00,        // cmp qword [rdx + 38h], 0
        0x48, 0x8B, 0x5B, 0x38,              // mov rbx, [rbx + 38h]
        0x8B, 0x45, 0x20,                    // mov eax, [rbp + 20h]
        0x48, 0x03, 0xC3,                    // add rax, rbx
        0x48, 0x83, 0xC4, 0x20, 0x5D, 0xC3,  // add rsp, 20h; pop rbp; ret
    };
    const auto check = [](const std::vector<std::uint8_t>& code, bool split) {
        FakeImage f;
        f.Code(0x1000, code);
        const std::uint32_t end = 0x1000 + static_cast<std::uint32_t>(code.size());
        // Split after the prologue, as the compiler does when it shrink-wraps.
        if (split) f.Chunk(0x1000, 0x1006), f.Chunk(0x1006, end, 0x1000);
        else f.Chunk(0x1000, end);
        const image::Image image = f.Make();
        discover::CheckValuePtr(image, 0x1000);
    };
    CHECK(!uht::test::Throws([&] { check(bt, false); }));
    CHECK(!uht::test::Throws([&] { check(shr, true); }));
    const std::vector<std::uint8_t> testByte = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20,  // push rbx; sub rsp, 20h
        0x48, 0x8B, 0xDA,                    // mov rbx, rdx
        0xF6, 0x41, 0x2A, 0x20,              // test byte [rcx + 2Ah], 20h
        0x74, 0x04,                          // je
        0x48, 0x8B, 0x5B, 0x38,              // mov rbx, [rbx + 38h]
        0x8B, 0x41, 0x20,                    // mov eax, [rcx + 20h]
        0x48, 0x03, 0xC3,                    // add rax, rbx
        0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3,  // add rsp, 20h; pop rbx; ret
    };
    CHECK(!uht::test::Throws([&] { check(testByte, false); }));
    std::vector<std::uint8_t> shifted = shr;
    shifted[15] = 0x16;  // shr rax, 16h
    CHECK(RefusedWith([&] { check(shifted, true); }, "tests no value-holder bit"));
    std::vector<std::uint8_t> elsewhere = shr;
    elsewhere[34] = 0x24;  // mov eax, [rbp + 24h]
    CHECK(RefusedWith([&] { check(elsewhere, true); }, "adds no property's offset"));
    // Without the chained chunk the body ends at the prologue.
    CHECK(RefusedWith([&] {
        FakeImage f;
        f.Code(0x1000, shr);
        f.Chunk(0x1000, 0x1006), f.Chunk(0x1006, 0x1000 + static_cast<std::uint32_t>(shr.size()));
        discover::CheckValuePtr(f.Make(), 0x1000);
    }, "reads no property's flags"));
}

// The native call reads the context inline; the script call through a getter
// it hands the stack to.
void TheStackContextIsReadInlineOrThroughAGetter() {
    FakeImage f;
    f.Code(0x1100, {
        0x48, 0x8B, 0xDA,              // mov rbx, rdx
        0x48, 0x8D, 0x55, 0xD0,        // lea rdx, [rbp - 30h]
        0x48, 0x8B, 0xCB,              // mov rcx, rbx
        0xFF, 0x50, 0x28,              // call [rax + 28h]
        0x48, 0x8B, 0x43, 0x18,        // mov rax, [rbx + 18h]
        0x45, 0x33, 0xC9,              // xor r9d, r9d
        0x4C, 0x8B, 0x43, 0x10,        // mov r8, [rbx + 10h]
        0x48, 0x85, 0xC0,              // test rax, rax
        0x75, 0x00,                    // jne
        0x48, 0x8B, 0x4B, 0x28,        // mov rcx, [rbx + 28h]
        0x48, 0x85, 0xC9,              // test rcx, rcx
        0xC3,
    });
    f.Chunk(0x1100, 0x1124);
    const std::vector<std::uint8_t> scripted = {
        0x48, 0x8B, 0xFA,              // mov rdi, rdx
        0x48, 0x8B, 0xCF,              // mov rcx, rdi
        0xE8, 0, 0, 0, 0,              // call the getter
        0xC3,
    };
    f.Code(0x1200, scripted);
    f.Rel32(0x1207, 0x1300);
    f.Chunk(0x1200, 0x120C);
    f.Code(0x1300, {0x48, 0x8B, 0x41, 0x18, 0x48, 0x85, 0xC0, 0xC3});  // mov rax, [rcx + 18h]; test rax, rax; ret
    f.Code(0x1400, scripted);
    f.Rel32(0x1407, 0x1500);
    f.Chunk(0x1400, 0x140C);
    f.Code(0x1500, {0x48, 0x8B, 0x41, 0x20, 0x48, 0x85, 0xC0, 0xC3});  // mov rax, [rcx + 20h]; ...
    const image::Image image = f.Make();
    CHECK(discover::StackContext(image, 0x1100, 0x1200) == 0x18);
    CHECK(RefusedWith([&] { discover::StackContext(image, 0x1100, 0x1400); }, "at +24 and the script call at +32"));
}

// 120 inlined weak releases call the free, five call something else.
void TheCountBlockFreeIsWhatTheWeakReleasesCall() {
    const auto build = [](int sites, FakeImage& f) {
        f.Code(0x1000, {0xC3});
        f.Chunk(0x1000, 0x1001);
        f.Code(0x1010, {0xC3});
        f.Chunk(0x1010, 0x1011);
        std::uint32_t at = 0x1100;
        for (int i = 0; i < sites + 5; ++i, at += 16) {
            // lock xadd [rcx + 4], eax; cmp eax, 1; jne +5; call free
            f.Code(at, {0xF0, 0x0F, 0xC1, 0x41, 0x04, 0x83, 0xF8, 0x01, 0x75, 0x05, 0xE8, 0, 0, 0, 0});
            f.Rel32(at + 11, i < sites ? 0x1000 : 0x1010);
        }
    };
    FakeImage f;
    build(120, f);
    CHECK(discover::RefCountFree(f.Make()) == 0x1000);
    FakeImage few;
    build(50, few);
    CHECK(RefusedWith([&] { discover::RefCountFree(few.Make()); }, "do not share one free"));
    // 120 to one free and 20 to another is not one free.
    FakeImage split;
    build(120, split);
    for (std::uint32_t i = 0, at = 0x1100 + 125 * 16; i < 20; ++i, at += 16) {
        split.Code(at, {0xF0, 0x0F, 0xC1, 0x41, 0x04, 0x83, 0xF8, 0x01, 0x75, 0x05, 0xE8, 0, 0, 0, 0});
        split.Rel32(at + 11, 0x1010);
    }
    CHECK(RefusedWith([&] { discover::RefCountFree(split.Make()); }, "the most call 120 times, the next 25"));
}

// The publish calls its params builder from a chunk away from its entry, with
// another function between; the bytes of a call inside another instruction
// are not a call.
void ThePublishsCallToTheParamsBuilderIsFound() {
    FakeImage f;
    f.Code(0x2000, {0xC3});
    f.Code(0x2100, {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0xF1, 0x90});  // sub rsp, 28h; mov rsi, rcx
    f.Chunk(0x2100, 0x2108);
    f.Code(0x2108, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0xC3});
    f.Chunk(0x2108, 0x2110);
    f.Code(0x2110, {0x48, 0x8B, 0xCE, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
    f.Rel32(0x2114, 0x2000);
    f.Chunk(0x2110, 0x211D, 0x2100);
    // mov eax, imm32 whose bytes read as a call to the builder from 0x2201
    f.Code(0x2200, {0xB8, 0xE8, 0, 0, 0, 0, 0xC3});
    f.Rel32(0x2202, 0x2000);
    f.Chunk(0x2200, 0x2207);
    // a caller that hands the builder something other than its own this
    f.Code(0x2300, {0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8, 0, 0, 0, 0, 0xC3});  // lea rcx, [rsp + 20h]; call
    f.Rel32(0x2306, 0x2000);
    f.Chunk(0x2300, 0x230B);
    const image::Image image = f.Make();
    CHECK(discover::PublishReturn(image, 0x2000) == 0x2118);
    FakeImage two;
    two.Code(0x2000, {0xC3});
    for (const std::uint32_t at : {0x2100u, 0x2200u}) {
        two.Code(at, {0xE8, 0, 0, 0, 0, 0xC3});
        two.Rel32(at + 1, 0x2000);
        two.Chunk(at, at + 6);
    }
    CHECK(RefusedWith([&] { discover::PublishReturn(two.Make(), 0x2000); }, "2 functions call the camera publish's params builder with their own this"));
    FakeImage twice;
    twice.Code(0x2000, {0xC3});
    twice.Code(0x2100, {0xE8, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0xC3});
    twice.Rel32(0x2101, 0x2000);
    twice.Rel32(0x2106, 0x2000);
    twice.Chunk(0x2100, 0x210B);
    CHECK(RefusedWith([&] { discover::PublishReturn(twice.Make(), 0x2000); }, "calls its params builder 2 times"));
}

// dir = normalise(target - muzzle) inlined, in a chunk of its own after the
// function's entry. The direction is in xmm9 where the two paths meet.
std::vector<std::uint8_t> InlineNormalise() {
    return {
        0x0F, 0x28, 0xC6,                                // 0   movaps xmm0, xmm6
        0x44, 0x0F, 0x28, 0xCE,                          // 3   movaps xmm9, xmm6
        0x66, 0x0F, 0x3A, 0x40, 0xC6, 0x7F,              // 7   dpps xmm0, xmm6, 7Fh
        0xF3, 0x0F, 0x51, 0xD8,                          // 13  sqrtss xmm3, xmm0
        0x41, 0x0F, 0x2E, 0xDA,                          // 17  ucomiss xmm3, xmm10
        0x74, 0x0F,                                      // 21  je 38
        0xF3, 0x0F, 0x10, 0x0D, 0, 0, 0, 0,              // 23  movss xmm1, [rip]
        0x0F, 0x28, 0xD3,                                // 31  movaps xmm2, xmm3
        0x44, 0x0F, 0x5E, 0xCB,                          // 34  divps xmm9, xmm3
        0x80, 0xBD, 0xE8, 0x01, 0, 0, 0x00,              // 38  cmp byte [rbp + 1E8h], 0
        0x44, 0x0F, 0x29, 0x8D, 0xA0, 0, 0, 0,           // 45  movaps [rbp + 0A0h], xmm9
    };
}

void TheShotsDirectionIsFoundAfterItsNormalise() {
    const auto image = [](const std::vector<std::uint8_t>& body, FakeImage& f) {
        f.Code(0x1000, {0x48, 0x83, 0xEC, 0x28, 0xE9, 0, 0, 0, 0});
        f.Rel32(0x1005, 0x1100);
        f.Chunk(0x1000, 0x1009);
        std::vector<std::uint8_t> code = body;
        code.push_back(0xC3);
        f.Code(0x1100, code);
        f.Chunk(0x1100, 0x1100 + static_cast<std::uint32_t>(code.size()), 0x1000);
        return f.Make();
    };
    FakeImage one;
    const discover::Found::Direction d = discover::Normalised(image(InlineNormalise(), one), discover::Part{0x1000, {}}, "the routine");
    CHECK(d && d.rva == 0x1100 + 38 && d.xmm == 9);

    std::vector<std::uint8_t> twice = InlineNormalise();
    const std::vector<std::uint8_t> again = InlineNormalise();
    twice.insert(twice.end(), again.begin(), again.end());
    FakeImage two;
    const discover::Found::Direction t = discover::Normalised(image(twice, two), discover::Part{0x1000, {}}, "the routine");
    CHECK(!t && t.why == "the routine normalises 2 directions inline, where it normalised one");

    // divps divides xmm9, which was copied from xmm7 and not from the vector
    // the length was taken of.
    std::vector<std::uint8_t> other = InlineNormalise();
    other[6] = 0xCF;  // movaps xmm9, xmm7
    FakeImage another;
    const discover::Found::Direction o = discover::Normalised(image(other, another), discover::Part{0x1000, {}}, "the routine");
    CHECK(!o && o.why == "the routine normalises 0 directions inline, where it normalised one");

    // A jump to 40, inside the cmp a hook at 38 moves.
    std::vector<std::uint8_t> into = {0xEB, 0x00};
    const std::vector<std::uint8_t> body = InlineNormalise();
    into.insert(into.end(), body.begin(), body.end());
    into[1] = 40;
    FakeImage jumps;
    const discover::Found::Direction j = discover::Normalised(image(into, jumps), discover::Part{0x1000, {}}, "the routine");
    CHECK(!j && j.why.find("jumps into the code after its normalise") != std::string::npos);

    FakeImage empty;
    empty.Chunk(0x1000, 0x1001);
    const discover::Found::Direction none = discover::Normalised(empty.Make(), discover::Part{0, "not there"}, "the routine");
    CHECK(!none && none.why == "no the routine: not there");
}

// Runs the aim's stub as a hook would: a harness loads xmm0-5, the direction's
// register and the volatile general registers with known values and sets the
// carry, jumps to the stub, and the stub's trampoline is the harness's tail,
// which stores them all for the test to read.
struct StubRun {
    float xmm[6][4], dir[4];
    float kept[10][4];  // the caller's xmm6-15, which the harness puts back
    std::uint64_t gpr[7];
    std::uint64_t flags;
};

int g_peels = 0;
bool g_peelAligned = false;
void TestPeel(float* v) noexcept {
    ++g_peels;
    // At a call the stack is 16-aligned, so the return address sits at 8 mod 16.
    g_peelAligned = reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress()) % 16 == 8;
    // Work the volatile registers the way a real peel's maths does.
    const double l = std::sqrt(static_cast<double>(v[0]) * v[0] + static_cast<double>(v[1]) * v[1]);
    v[0] = static_cast<float>(v[0] * 2.0), v[1] = -v[1], v[2] = static_cast<float>(v[2] + l * 0.0 + 1.0);
}

// `skew` enters the stub with the stack 8 bytes off 16, as it may be in the
// middle of a routine.
void RunStub(int dir, bool skew, StubRun& run) {
    std::vector<std::uint8_t> h;
    const auto u32 = [&h](std::uint32_t v) { h.insert(h.end(), reinterpret_cast<std::uint8_t*>(&v), reinterpret_cast<std::uint8_t*>(&v) + 4); };
    const auto u64 = [&h](std::uint64_t v) { h.insert(h.end(), reinterpret_cast<std::uint8_t*>(&v), reinterpret_cast<std::uint8_t*>(&v) + 8); };
    // movups xmmN, [rbx + at] or movups [rbx + at], xmmN
    const auto xmm = [&](bool store, int n, std::uint32_t at) {
        if (n >= 8) h.push_back(0x44);
        h.insert(h.end(), {0x0F, static_cast<std::uint8_t>(store ? 0x11 : 0x10), static_cast<std::uint8_t>(0x83 | ((n & 7) << 3))});
        u32(at);
    };
    const std::uint32_t xmmAt = offsetof(StubRun, xmm), dirAt = offsetof(StubRun, dir), gprAt = offsetof(StubRun, gpr),
                        flagsAt = offsetof(StubRun, flags), keptAt = offsetof(StubRun, kept);
    h.insert(h.end(), {0x53, 0x48, 0x89, 0xCB});  // push rbx; mov rbx, rcx
    for (int n = 6; n < 16; ++n) xmm(true, n, keptAt + 16 * (n - 6));
    for (int n = 0; n < 6; ++n) xmm(false, n, xmmAt + 16 * n);
    xmm(false, dir, dirAt);
    // mov rax, rcx, rdx, r8-r11, each to its own sentinel
    const std::uint8_t movs[7][2] = {{0x48, 0xB8}, {0x48, 0xB9}, {0x48, 0xBA}, {0x49, 0xB8}, {0x49, 0xB9}, {0x49, 0xBA}, {0x49, 0xBB}};
    for (int i = 0; i < 7; ++i) h.insert(h.end(), {movs[i][0], movs[i][1]}), u64(0x5151000000000000ull + i);
    if (skew) h.insert(h.end(), {0x48, 0x83, 0xEC, 0x08});  // sub rsp, 8
    h.push_back(0xF9);                                       // stc
    const std::size_t jump = h.size();
    h.push_back(0xE9), u32(0);  // jmp stub
    const std::size_t tail = h.size();
    h.push_back(0x9C), h.insert(h.end(), {0x8F, 0x83}), u32(flagsAt);  // pushfq; pop [rbx + flags]
    if (skew) h.insert(h.end(), {0x48, 0x83, 0xC4, 0x08});            // add rsp, 8
    for (int n = 0; n < 6; ++n) xmm(true, n, xmmAt + 16 * n);
    xmm(true, dir, dirAt);
    const std::uint8_t stores[7][3] = {{0x48, 0x89, 0x83}, {0x48, 0x89, 0x8B}, {0x48, 0x89, 0x93}, {0x4C, 0x89, 0x83},
                                       {0x4C, 0x89, 0x8B}, {0x4C, 0x89, 0x93}, {0x4C, 0x89, 0x9B}};
    for (int i = 0; i < 7; ++i) h.insert(h.end(), {stores[i][0], stores[i][1], stores[i][2]}), u32(gprAt + 8 * i);
    for (int n = 6; n < 16; ++n) xmm(false, n, keptAt + 16 * (n - 6));
    h.insert(h.end(), {0x5B, 0xC3});  // pop rbx; ret

    std::vector<std::uint8_t> stub = aim_stub::Make(dir, &TestPeel);
    auto* mem = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!mem) throw std::runtime_error("no memory for the stub's run");
    const std::size_t stubAt = (h.size() + 15) & ~std::size_t{15};
    const std::uint64_t back = reinterpret_cast<std::uint64_t>(mem + tail);
    std::memcpy(stub.data() + stub.size() - 8, &back, 8);
    const std::int32_t rel = static_cast<std::int32_t>(stubAt - (jump + 5));
    std::memcpy(h.data() + jump + 1, &rel, 4);
    std::memcpy(mem, h.data(), h.size());
    std::memcpy(mem + stubAt, stub.data(), stub.size());
    FlushInstructionCache(GetCurrentProcess(), mem, 0x1000);
    reinterpret_cast<void (*)(StubRun*)>(mem)(&run);
    VirtualFree(mem, 0, MEM_RELEASE);
}

void TheAimStubPeelsTheDirectionAndKeepsEverythingElse() {
    for (const auto [dir, skew] : {std::pair{9, false}, std::pair{4, true}, std::pair{15, true}, std::pair{0, false}}) {
        StubRun run{};
        for (int n = 0; n < 6; ++n)
            for (int i = 0; i < 4; ++i) run.xmm[n][i] = static_cast<float>(n * 10 + i);
        const float in[4] = {0.25f, 0.5f, -0.75f, 7.0f};
        std::memcpy(run.dir, in, sizeof in);
        const int peels = g_peels;
        g_peelAligned = false;
        RunStub(dir, skew, run);
        CHECK(g_peels == peels + 1);
        CHECK(g_peelAligned);
        CHECK(run.dir[0] == 0.5f && run.dir[1] == -0.5f && run.dir[2] == 0.25f && run.dir[3] == 7.0f);
        for (int n = 0; n < 6; ++n) {
            if (n == dir) continue;
            for (int i = 0; i < 4; ++i) CHECK(run.xmm[n][i] == static_cast<float>(n * 10 + i));
        }
        for (int i = 0; i < 7; ++i) CHECK(run.gpr[i] == 0x5151000000000000ull + i);
        CHECK((run.flags & 1) == 1);
    }
}

// The hook as the backend makes it, through MinHook, at an instruction in the
// middle of a function: v = load; join: movaps xmm0, v; shufps xmm0, xmm0, 0;
// store v back and xmm0 to `out`. The peel runs before the moved instructions,
// so `out` is the turned direction's x four times.
void TheAimHookRunsThroughMinHook() {
    const std::vector<std::uint8_t> code = {
        0x0F, 0x10, 0x21,              // 0  movups xmm4, [rcx]
        0x0F, 0x28, 0xC4,              // 3  movaps xmm0, xmm4      <- the hook
        0x0F, 0xC6, 0xC0, 0x00,        // 6  shufps xmm0, xmm0, 0
        0x0F, 0x11, 0x21,              // 10 movups [rcx], xmm4
        0x0F, 0x11, 0x02,              // 13 movups [rdx], xmm0
        0xC3,                          // 16 ret
    };
    auto* fn = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!fn) throw std::runtime_error("no memory for the hooked function");
    std::memcpy(fn, code.data(), code.size());
    DWORD old;
    VirtualProtect(fn, 0x1000, PAGE_EXECUTE_READ, &old);
    aim_stub::Install(fn + 3, 4, &TestPeel, "the test function's direction");
    float v[4] = {0.25f, 0.5f, -0.75f, 7.0f}, out[4] = {};
    const int peels = g_peels;
    reinterpret_cast<void (*)(float*, float*)>(fn)(v, out);
    CHECK(g_peels == peels + 1);
    CHECK(v[0] == 0.5f && v[1] == -0.5f && v[2] == 0.25f && v[3] == 7.0f);
    CHECK(out[0] == 0.5f && out[1] == 0.5f && out[2] == 0.5f && out[3] == 0.5f);
    CHECK(cameraunlock::hooks::HookManager::Instance().RemoveHook(fn + 3) == cameraunlock::hooks::HookStatus::Ok);
    // A hook that cannot be made says why: MinHook will not hook memory that is not code.
    std::vector<std::uint8_t> data(64, 0x90);
    CHECK(RefusedWith([&] { aim_stub::Install(data.data(), 4, &TestPeel, "a data buffer"); }, "a data buffer"));
    VirtualFree(fn, 0, MEM_RELEASE);
}

}  // namespace

void AnEyesLensEndsWhereTheHeadsetsDoes() {
    const float turn = 3.14159265f / 180;
    for (const vr::Fov sides : {vr::Fov{-54 * turn, 40 * turn, 44 * turn, -55 * turn}, vr::Fov{-45 * turn, 45 * turn, 45 * turn, -45 * turn}}) {
        for (const bool right : {false, true}) {
            const vr::Fov f = lens::Drawn(right ? vr::Fov{-sides.right, -sides.left, sides.up, sides.down} : sides);
            CHECK(f.up == -f.down && f.up >= sides.up && f.down <= sides.down);
            const lens::Eye e = lens::Of(f, right);
            CHECK(std::fabs(e.camera.fov - 2 * f.up / turn) < 1e-3f);
            // As the engine works the sides out.
            std::vector<std::uint8_t> eye(0x3E0);
            lens::Give(eye.data(), e);
            const auto at = [&](std::size_t o) { float v; std::memcpy(&v, eye.data() + o, sizeof v); return v; };
            CHECK(at(0x2C) == 1);
            const float t = std::tan(at(0x20) * turn / 2) * at(0x28), x = (right ? 0.5f : -0.5f) * at(0x3C0);
            CHECK(std::fabs(-t - x / at(0x3C4) - std::tan(f.left)) < 1e-4f);
            CHECK(std::fabs(t - x / at(0x3C4) - std::tan(f.right)) < 1e-4f);
            // What the engine widens its choice of things to draw by.
            CHECK(std::fabs(e.apart) < 0.065f && e.ahead > 0);
        }
    }
    const vr::Fov left = lens::Drawn({-54 * turn, 40 * turn, 44 * turn, -55 * turn}), right = lens::Drawn({-40 * turn, 54 * turn, 44 * turn, -55 * turn});
    const lens::Camera all = lens::Around({left, right});
    CHECK(std::fabs(all.fov - 110) < 1e-3f);
    CHECK(std::fabs(std::tan(all.fov * turn / 2) * all.aspect - std::tan(54 * turn)) < 1e-4f);
}

void AMarkIsOnThePanelWhereItsPlaceIsSeenThroughIt() {
    // The panel is 2 m ahead of where the player stands, 1.4 m to either side and 0.7875 m up and down.
    for (const vr::Vec head : {vr::Vec{0, 0, 0}, vr::Vec{0.25f, 0.1f, 0}, vr::Vec{-0.25f, 0, 0.2f}}) {
        const vr::Edges e = vr::EdgesOfHud(head, 16.0f / 9);
        // Through half way to the right and a quarter down, from the head to a place five times as far.
        const std::array<float, 3> panel{2 - head[2], 0.7f - head[0], -0.196875f - head[1]};
        const auto at = lens::Through(e, {5 * panel[0], 5 * panel[1], 5 * panel[2]});
        CHECK(std::fabs(at[0] - 0.5f) < 1e-5f && std::fabs(at[1] + 0.25f) < 1e-5f);
    }
    const auto behind = lens::Through(vr::EdgesOfHud({0, 0, 0}, 16.0f / 9), {-3, -1, 1});
    CHECK((behind == std::array<float, 2>{-1, 1}));
}

void EyesOfAHeadsetWithAngledScreensAreTurnedApart() {
    const auto turned = [](float degrees) { return std::array<float, 4>{0, 0, std::sin(degrees * 3.14159265f / 360), std::cos(degrees * 3.14159265f / 360)}; };
    CHECK(!lens::TurnedApart(turned(30), turned(30)));
    CHECK(!lens::TurnedApart(turned(0.05f), turned(0)));
    CHECK(lens::TurnedApart(turned(2.86f), turned(-2.86f)));
    CHECK(lens::TurnedApart(turned(180), turned(180.5f)));
}

// `stub`, with a jump to `on` as eyes.cpp adds it.
std::uint64_t Runs(std::function<stubs::Code(std::uint64_t to)> stub, const std::vector<std::uint8_t>& to,
                   const std::vector<std::uint8_t>& on) {
    auto* page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!page) throw std::runtime_error("no memory for the stub");
    const auto address = [&](std::size_t at) { return reinterpret_cast<std::uint64_t>(page + at); };
    std::copy(to.begin(), to.end(), page + 0x200);
    std::copy(on.begin(), on.end(), page + 0x300);
    stubs::Code code = stub(address(0x200));
    code.Jump(address(0x300));
    std::copy(code.All().begin(), code.All().end(), page);
    DWORD old;
    VirtualProtect(page, 0x1000, PAGE_EXECUTE_READ, &old);
    const std::uint64_t out = reinterpret_cast<std::uint64_t (*)()>(page)();
    VirtualFree(page, 0, MEM_RELEASE);
    return out;
}

void AnEyeStubGoesWhereItIsSent() {
    const std::vector<std::uint8_t> one{0xB8, 1, 0, 0, 0, 0xC3}, two{0xB8, 2, 0, 0, 0, 0xC3};  // mov eax, n; ret
    for (const std::uint8_t drawing : {std::uint8_t{0}, std::uint8_t{1}})
        CHECK(Runs([&](std::uint64_t to) { return stubs::Skips(&drawing, to); }, two, one) == (drawing ? 2u : 1u));
}

void TheWindowKeepsItsSizeWhileThePictureHasOurs() {
    // lea eax, [r11 * 2 + r10], which a window 1280 wide and 720 tall makes 3280.
    const std::vector<std::uint8_t> sum{0x43, 0x8D, 0x04, 0x5A, 0xC3};
    std::vector<std::uint8_t> asks{0x41, 0xBB, 1, 0, 0, 0, 0x41, 0xBA, 5, 0, 0, 0};  // mov r11d, 1; mov r10d, 5
    asks.insert(asks.end(), sum.begin(), sum.end());
    std::uint32_t window[2]{1280, 720};
    CHECK(Runs([&](std::uint64_t to) { return stubs::Sizes(&window, to); }, sum, asks) == 3280);
    window[0] = 0;
    CHECK(Runs([&](std::uint64_t to) { return stubs::Sizes(&window, to); }, sum, asks) == 7);
}

void AFramesCameraIsTheNearestPlacedOne() {
    const std::array<float, 4> q{0, 0, 0, 1}, turned{0, 0, 0.002f, 1};
    const std::array<std::int32_t, 3> still{lens::Marked(-80001, 2), 500, 9}, next{lens::Marked(-80001, 3), 500, 9};
    CHECK(still != next && std::abs(still[0] + 80001) < 8 && std::abs(next[0] + 80001) < 8);
    CHECK(lens::Apart(still, q, still, q) == 0.0);
    // A head that is still, and one that moved a millimetre: the frame's own is nearer than the one after it.
    CHECK(lens::Apart(still, q, next, q).value() > 0);
    CHECK(lens::Apart(still, q, {still[0] + 131, 500, 9}, q).value() > lens::Apart(still, q, next, q).value());
    CHECK(!lens::Apart(still, q, {still[0] + 2000, 500, 9}, q));
    CHECK(!lens::Apart(still, q, still, turned));
}

void TheEnginesOwnModeIsGivenBackOnlyOnceItIsOff() {
    using Step = lens::Asking::Step;
    lens::Asking asking;
    const auto after = [&](bool on, int ticks) {
        Step last = Step::None;
        int steps = 0;
        for (int i = 0; i < ticks; ++i)
            if (const Step s = asking.Tick(on); s != Step::None) last = s, ++steps;
        CHECK(steps <= 1);
        return last;
    };
    CHECK(after(false, 20) == Step::None);
    CHECK(after(true, 1) == Step::Take);
    CHECK(after(true, 8) == Step::None);
    CHECK(after(true, 20) == Step::Draw);
    CHECK(after(false, 1) == Step::Stop);
    // A menu that was up for a moment: the player's own setting is not read again while ours is in its place.
    CHECK(after(false, 4) == Step::None);
    CHECK(after(true, 9) == Step::None);
    CHECK(after(true, 1) == Step::Draw);
    CHECK(after(false, 1) == Step::Stop);
    CHECK(after(false, 20) == Step::GiveBack);
    CHECK(after(false, 20) == Step::None);
    CHECK(after(true, 1) == Step::Take);
}

void TheEnginesAnswersGoWhereItReadsThem() {
    // What reads one: the last float of xmm10, the second of xmm11, or the second at rbp + 0x910.
    const stubs::Told told{{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10}};
    std::vector<std::uint8_t> frame(0xA00);
    const auto asks = [&](std::vector<std::uint8_t> read) {
        std::vector<std::uint8_t> to = std::move(read);
        to.insert(to.end(), {0x5D, 0xC3});  // pop rbp; ret
        return Runs(
            [&](std::uint64_t on) {
                stubs::Code c;
                c.Bytes({0x55, 0x48, 0xBD}), c.U64(reinterpret_cast<std::uint64_t>(frame.data()));  // push rbp; mov rbp, frame
                const stubs::Code tells = stubs::Tells(&told, on);
                for (const std::uint8_t b : tells.All()) c.Bytes({b});
                return c;
            },
            to, {0xCC});
    };
    const auto bits = [](float f) { std::uint32_t u; std::memcpy(&u, &f, 4); return u; };
    CHECK(static_cast<std::uint32_t>(asks({0x45, 0x0F, 0xC6, 0xD2, 0xFF, 0x66, 0x44, 0x0F, 0x7E, 0xD0})) == bits(4));  // shufps xmm10, xmm10, 0xFF; movd eax, xmm10
    CHECK(static_cast<std::uint32_t>(asks({0x45, 0x0F, 0xC6, 0xDB, 0x55, 0x66, 0x44, 0x0F, 0x7E, 0xD8})) == bits(6));  // shufps xmm11, xmm11, 0x55; movd eax, xmm11
    float panel[2];
    std::memcpy(panel, frame.data() + 0x910, sizeof panel);
    CHECK(panel[0] == 9 && panel[1] == 10);
}

std::uint32_t g_drawnId = 0;
const std::uint8_t* g_drawnNode = nullptr;

void TheHudsStepIsToldWithItsTextureAndItself() {
    std::uint32_t id = 77;
    std::uint8_t node = 0;
    const std::uint64_t out = Runs(
        [&](std::uint64_t) {
            stubs::Code c;
            c.Bytes({0x55, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x28});                    // push rbp; push r14; sub rsp, 0x28
            c.Bytes({0x48, 0xBD}), c.U64(reinterpret_cast<std::uint64_t>(&id));     // mov rbp, &id
            c.Bytes({0x49, 0xBE}), c.U64(reinterpret_cast<std::uint64_t>(&node));   // mov r14, &node
            const stubs::Code calls = stubs::Calls([](std::uint32_t i, const std::uint8_t* n) { g_drawnId = i, g_drawnNode = n; });
            for (const std::uint8_t b : calls.All()) c.Bytes({b});
            return c;
        },
        {}, {0x48, 0x83, 0xC4, 0x28, 0x41, 0x5E, 0x5D, 0xB8, 3, 0, 0, 0, 0xC3});    // add rsp, 0x28; pop r14; pop rbp; mov eax, 3; ret
    CHECK(out == 3 && g_drawnId == 77 && g_drawnNode == &node);
}

float* g_stillMatrix = nullptr;
const std::uint8_t* g_stillCamera = nullptr;

void TheStepForStillThingsIsToldWithItsMatrixAndItsCamera() {
    float held[24]{};
    std::uint8_t camera = 0;
    const std::uint64_t out = Runs(
        [&](std::uint64_t) {
            stubs::Code c;
            c.Bytes({0x55, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x28});                      // push rbp; push r14; sub rsp, 0x28
            c.Bytes({0x48, 0xBD}), c.U64(reinterpret_cast<std::uint64_t>(held + 8));  // mov rbp, held + 0x20
            c.Bytes({0x49, 0xBE}), c.U64(reinterpret_cast<std::uint64_t>(&camera));   // mov r14, &camera
            const stubs::Code moves = stubs::Moves([](float* m, const std::uint8_t* of) { g_stillMatrix = m, g_stillCamera = of; });
            for (const std::uint8_t b : moves.All()) c.Bytes({b});
            return c;
        },
        {}, {0x48, 0x83, 0xC4, 0x28, 0x41, 0x5E, 0x5D, 0xB8, 3, 0, 0, 0, 0xC3});      // add rsp, 0x28; pop r14; pop rbp; mov eax, 3; ret
    CHECK(out == 3 && g_stillMatrix == held && g_stillCamera == &camera);
}

// 0 where it is refused.
std::uint32_t Alone(FakeImage fake, const char* shape) {
    fake.Chunk(0x1000, 0x1010);
    const image::Image made = fake.Make();
    try {
        return stereo_sites::Only(made, shape, "it");
    } catch (const std::runtime_error&) {
        return 0;
    }
}

void AShapeIsFoundOnlyWhereItIsAlone() {
    const std::vector<std::uint8_t> code{0x0F, 0xB6, 0x11, 0x05, 0x90};
    FakeImage one;
    one.Code(0x1200, code);
    CHECK(Alone(one, "0F B6 ? 05") == 0x1200);
    CHECK(Alone(one, "0F B6 ? 06") == 0);
    FakeImage two;
    two.Code(0x1200, code);
    two.Code(0x1201 + 8, code);
    CHECK(Alone(two, "0F B6 ? 05") == 0);
    // Cut off by the end of the code.
    FakeImage cut;
    cut.Code(FakeImage::kText + FakeImage::kTextSize - 3, {0x0F, 0xB6, 0x11, 0x05});
    CHECK(Alone(cut, "0F B6 ? 05") == 0);
}

// How far to the side and up of `camera`, moved a little ahead as the engine does, the place `at` is, as a part of what it sees.
std::array<double, 2> Within(const lens::Camera& camera, const cameraunlock::unreal::FVector& at) {
    const double up = std::tan(camera.fov * std::numbers::pi / 360), ahead = at.X - 0.025;
    return {std::fabs(at.Y) / ahead / (up * camera.aspect), std::fabs(at.Z) / ahead / up};
}

void OneCameraSeesAllThatBothEyesDo() {
    using cameraunlock::unreal::FVector;
    namespace un = cameraunlock::unreal;
    const auto angle = [](double degrees) { return static_cast<float>(degrees * std::numbers::pi / 180); };
    const vr::Fov left = lens::Drawn({angle(-54), angle(40), angle(44), angle(-55)}), right = lens::Drawn({angle(-40), angle(54), angle(44), angle(-55)});
    for (const double cant : {0.0, 3.0, 10.0}) {
        const std::array<lens::Seat, 2> eyes{{{left, {0, -0.034, 0}, un::QuatFromEulerDeg(0, -cant, 0)}, {right, {0, 0.034, 0}, un::QuatFromEulerDeg(0, cant, 0)}}};
        const lens::Camera sees = lens::Seeing(eyes);
        double most = 0;
        for (const lens::Seat& eye : eyes)
            for (const double y : {std::tan(eye.fov.left), std::tan(eye.fov.right)})
                for (const double z : {std::tan(eye.fov.up), std::tan(eye.fov.down)}) {
                    const FVector to = un::QuatRotateVec(eye.turn, {1, y, z});
                    for (const double off : {0.5, 1.0, 5.0, 500.0}) {
                        const double by = off / to.X;
                        const auto [across, up] = Within(sees, {off, eye.at.Y + to.Y * by, eye.at.Z + to.Z * by});
                        CHECK(across <= 1 && up <= 1);
                        most = std::max({most, across, up});
                    }
                }
        // And not much more than they do.
        CHECK(most > 0.98);
    }
}

void WhatChoosesWhatIsDrawnIsFound() {
    FakeImage fake;
    fake.Chunk(0x1000, 0x1010);
    fake.Code(0x1100, {0x8D, 0x54, 0x24, 0x20, 0xF3, 0x44, 0x0F, 0x2C, 0xC0, 0x41, 0x2B, 0xC0, 0x4C, 0x8D, 0x47, 0x10, 0x89, 0x44, 0x24, 0x28, 0xE8, 0x10, 0, 0, 0});
    fake.Code(0x1180, {0xFF, 0x90, 0xE8, 0x02, 0, 0, 0x80, 0xBB, 0xF3, 0x01, 0, 0, 0, 0x75, 0x0D, 0x48, 0x8D, 0x54, 0x24, 0x20, 0x48, 0x8B, 0xCB, 0xE8});
    fake.Code(0x1200, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x60, 0xF3, 0x0F, 0x10, 0x41, 0x20, 0x48, 0x8B, 0xD9, 0xF3, 0x0F, 0x59, 0x05, 1, 2, 3, 4, 0x0F, 0x29, 0x74, 0x24, 0x50, 0xF3, 0x0F, 0x10, 0xB1, 0xC4, 0x03, 0, 0});
    const image::Image made = fake.Make();
    const stereo_sites::Foliage foliage = stereo_sites::FindFoliage(made);
    CHECK(foliage.place == 0x1129 && foliage.told == 0x1186);
    CHECK(stereo_sites::FindCullPair(made) == 0x1200);
}

// An engine's camera, and what the engine's own code does to it.
struct FakeCamera {
    alignas(16) std::uint8_t bytes[0x3E0]{};
    float Get(std::size_t o) const { float v; std::memcpy(&v, bytes + o, sizeof v); return v; }
    void Put(std::size_t o, float v) { std::memcpy(bytes + o, &v, sizeof v); }
};

void AHeadsetsWideLensKeepsHowFarThingsAreSeen() {
    using lens::kFarness;
    const auto update = [](std::uint8_t*) {};
    for (const float degrees : {90.0f, 97.4f, 110.0f, 120.0f}) {
        const lens::Camera around{degrees, 1.1f};
        // As the engine makes it from a lens.
        const auto made = [](FakeCamera& c, float fov) {
            const float t = std::tan(fov / 2 * std::numbers::pi_v<float> / 180);
            c.Put(lens::kFov, fov), c.Put(kFarness, std::max(1.6984f * t * t, 1.0f));
        };
        float farness = 1;
        FakeCamera first;
        made(first, 51), first.Put(lens::kZoom, 2);
        lens::Widen(first.bytes, around, farness, update);
        CHECK(first.Get(lens::kFov) == degrees && first.Get(lens::kAspect) == 1.1f && first.Get(lens::kZoom) == 1 && first.Get(kFarness) == 1);
        // Made again from the wide lens, on the way to drawing.
        FakeCamera again;
        made(again, degrees);
        CHECK(again.Get(kFarness) > 1.6f);
        lens::Widen(again.bytes, around, farness, update);
        CHECK(again.Get(kFarness) == 1);
        // A player who has a wide lens on the screen keeps what the game has for it.
        FakeCamera wide;
        made(wide, 85);
        const float games = wide.Get(kFarness);
        lens::Widen(wide.bytes, around, farness, update);
        made(again, degrees);
        lens::Widen(again.bytes, around, farness, update);
        CHECK(games > 1.4f && wide.Get(kFarness) == games && again.Get(kFarness) == games);
    }
}

void AHeadsetsCullingCameraKeepsHowFarThingsAreSeen() {
    using lens::kFarness;
    const auto engines = [](std::uint8_t* c) { const float wide[2] = {120, 3.5f}; std::memcpy(c + lens::kFov, wide, sizeof wide); };
    int updated = 0;
    const auto update = [&](std::uint8_t*) { ++updated; };
    FakeCamera camera;
    camera.Put(lens::kFov, 50), camera.Put(kFarness, 1), camera.Put(lens::kZoom, 2);
    lens::Cull(camera.bytes, lens::Camera{114, 0.95f}, engines, update);
    CHECK(updated == 1 && camera.Get(kFarness) == 1);
    CHECK(camera.Get(lens::kFov) == 114 && camera.Get(lens::kAspect) == 0.95f && camera.Get(lens::kZoom) == 1);
    // On a 3D screen it is the engine's own.
    lens::Cull(camera.bytes, std::nullopt, engines, update);
    CHECK(updated == 1 && camera.Get(kFarness) == 3.5f);
}

void AGameThatPlacesNoCameraIsNotDrawnForBothEyes() {
    view::Placing placing;
    std::uint32_t placed = 1;
    CHECK(placing.Goes(placed));
    // A frame or two between the camera's own is no reason to go back to one eye.
    for (int i = 0; i < 5; ++i) CHECK(placing.Goes(placed));
    for (int i = 0; i < 100; ++i) CHECK(placing.Goes(++placed));
    // Loading: for good. A headset is given up on after 10 s without a picture, so this is in time from 3 frames a second up.
    int went = 0;
    for (int i = 0; i < 1000; ++i) went += placing.Goes(placed);
    CHECK(went == view::Placing::kMostWithout - 1);
    // In play.
    CHECK(placing.Goes(++placed));
}

void PlantsAreChosenFromWhereTheHeadFaces() {
    namespace un = cameraunlock::unreal;
    FakeCamera camera;
    const view::Pose clean{{131072, 262144, 0}, {0, 0, 0, 1}};
    std::memcpy(camera.bytes, clean.fixed, sizeof clean.fixed);
    std::memcpy(camera.bytes + 0x10, clean.q, sizeof clean.q);
    view::Pose placed{};
    const auto place = [&](std::uint8_t*, const std::int32_t* fixed, const float* q) { std::copy(fixed, fixed + 3, placed.fixed), std::copy(q, q + 4, placed.q); };
    const auto faces = [&](double yaw) {
        const uht::Rot r = frame::RotFromRed(placed.q);
        CHECK(std::fabs(r.yaw - yaw) < 0.01 && std::fabs(r.pitch) < 0.01);
    };
    // Inside, 50 degrees to the side and leaning 20 cm to the right, which is the engine's first axis.
    const auto standing = view::FaceTheHead(camera.bytes, [](const view::Pose& p) { return std::optional(view::Stood(p, {0, 20, 0}, un::QuatFromEulerDeg(0, 50, 0), 3)); }, place);
    CHECK(standing && standing->slot == 3);
    faces(50);
    CHECK(std::abs(placed.fixed[0] - (131072 + 26214)) < 9 && (placed.fixed[0] & 7) == 3 && placed.fixed[1] == 262144);
    // On a screen, with a tracker.
    const auto tracked = view::FaceTheHead(camera.bytes, [](const view::Pose& p) {
        return std::optional(view::Tracked(p, [](uht::Vec3& at, uht::Rot& r) { at.x += 10, r.yaw -= 30; }));
    }, place);
    CHECK(tracked && !tracked->slot);
    faces(-30);
    CHECK(placed.fixed[0] == 131072 && std::abs(placed.fixed[1] - (262144 + 13107)) < 2);
    // With no head to follow it is left as the game made it.
    placed = {};
    CHECK(!view::FaceTheHead(camera.bytes, [](const view::Pose&) { return std::optional<view::Posed>(); }, place) && placed.q[3] == 0);
}

void EffectsForAFlatPictureAreLeftOutInAHeadset() {
    const std::uint64_t all = ~0ull;
    CHECK(lens::Effects(all, false, false) == all);
    CHECK(lens::Effects(all, true, false) == (all & ~0x400A00A4ull));
    CHECK(lens::Effects(all, false, true) == (all & ~0x1000000ull));
    CHECK(lens::Effects(all, true, true) == (all & ~0x410A00A4ull));
}

void FrameGenerationGoesOnWhereItIsNotToRun() {
    FakeImage fake;
    fake.Chunk(0x1000, 0x1010);
    fake.Code(0x1200, {0x44, 0x38, 0xB3, 0x0C, 0x04, 0, 0, 0x74, 0x40, 0x44, 0x38, 0xB3, 0xF2, 0x01, 0, 0, 0x74, 0x37, 0x0F, 0xB6, 0x83, 0x0E, 0x04, 0, 0});
    fake.Code(0x12C0, {0x80, 0xB8, 0x61, 0x0F, 0, 0, 0, 0x75, 0x05, 0x40, 0xB6, 0x01, 0xEB, 0x03, 0x40, 0x32, 0xF6});
    const auto found = stereo_sites::FrameGeneration(fake.Make());
    CHECK(found[0].at == 0x1200 && found[0].no == 0x1249);
    CHECK(found[1].at == 0x12C0 && found[1].no == 0x12CE);  // xor sil, sil
}

void AmdsFrameGenerationIsNotAskedFor() {
    CHECK(lens::WithoutAmds(0) == 0 && lens::WithoutAmds(1) == 1 && lens::WithoutAmds(4) == 4);
    CHECK(lens::WithoutAmds(2) == 0 && lens::WithoutAmds(3) == 0);
}

void WhatWorksOutHowFarStillThingsMovedIsFound() {
    FakeImage fake;
    fake.Chunk(0x1000, 0x1010);
    fake.Code(0x1200, {0xF3, 0x41, 0x0F, 0x10, 0x86, 0xC8, 0x03, 0, 0, 0x0F, 0xC6, 0xEB, 0xDD, 0xF3, 0x0F, 0x11, 0x45, 0x24, 0xF3, 0x0F, 0x11, 0x4D, 0x28,
                       0x0F, 0x29, 0x55, 0xE0, 0x0F, 0x29, 0x65, 0xF0, 0x0F, 0x29, 0x6D, 0x10, 0x48, 0x85, 0xF6});
    CHECK(stereo_sites::FindStillMoved(fake.Make()) == 0x1223);
}

// 0 where it is refused. `to` is where a frame with one eye goes on.
std::uint32_t ShadedWith(std::uint8_t to, bool eyesInTurn) {
    FakeImage fake;
    fake.Chunk(0x1000, 0x1010);
    std::vector<std::uint8_t> frames{0xF3, 0x0F, 0x11, 0x4C, 0x24, 0x34, 0x0F, 0x28, 0xCE, 0xF3, 0x0F, 0x11, 0x44, 0x24, 0x30, 0xF3, 0x0F, 0x10, 0x83, 0x28, 0x03, 0x00, 0x00, 0xF3, 0x0F, 0x5E, 0xCA, 0xF3, 0x0F, 0x5E, 0xC2, 0xF3, 0x0F, 0x59, 0x8B, 0x18, 0x03, 0x00, 0x00, 0xF3, 0x0F, 0x11, 0x44, 0x24, 0x38, 0xF3, 0x0F, 0x11, 0x4C, 0x24, 0x3C, 0x0F, 0x85};
    for (const std::uint8_t b : {to, std::uint8_t{0}, std::uint8_t{0}, std::uint8_t{0}}) frames.push_back(b);
    fake.Code(0x1100, frames);
    fake.Code(0x1140, {0xC7, 0x45, 0x14, 0x01, 0x00, 0x00, 0x00, 0x74, 0x07, 0x48, 0x8B, 0x93, 0xD0, 0x03, 0x00, 0x00});
    fake.Code(eyesInTurn ? 0x1160 : 0x1180, {0xF3, 0x0F, 0x11, 0x4D, 0xF4, 0x0F, 0x28, 0xCE, 0xF3, 0x0F, 0x11, 0x45, 0xF0});
    fake.Code(eyesInTurn ? 0x1180 : 0x1160, {0xF3, 0x0F, 0x11, 0x45, 0x00, 0xF3, 0x0F, 0x10, 0x85, 0xC8, 0x04, 0x00, 0x00, 0xF3, 0x0F, 0x11, 0x4D, 0x04});
    fake.Code(0x11A0, {0xF6, 0x05, 0x01, 0x02, 0x03, 0x04, 0x01, 0x75, 0x15, 0x49, 0x8B, 0x0E, 0x48, 0x8B, 0x01, 0xFF, 0x50, 0x20, 0x41, 0xB0, 0x12, 0x83, 0xB8, 0xA4, 0x0F, 0x00, 0x00, 0x04, 0x75, 0x03, 0x41, 0xB0, 0x11, 0x48, 0x8D, 0x95, 0xA0, 0x00, 0x00, 0x00, 0x49, 0x8B, 0xCE, 0xE8});
    try {
        return stereo_sites::FindShaded(fake.Make());
    } catch (const std::runtime_error&) {
        return 0;
    }
}

void WhatDarkensCornersIsFound() {
    CHECK(ShadedWith(0x67, true) == 0x11A0);
    CHECK(ShadedWith(0x66, true) == 0);
    CHECK(ShadedWith(0x67, false) == 0);
}

// What darkens corners looks for what is near a place, from that place. Gone to by the frame's lens and back by the eye's own, as
// it was, a place in a headset is a quarter further from the middle than it is.
void ThePlaceThatIsDarkenedIsWhereItIsInItsEye() {
    const std::array<vr::Fov, 2> quest{lens::Drawn({-0.95f, 0.70f, 0.77f, -0.96f}), lens::Drawn({-0.70f, 0.95f, 0.77f, -0.96f})};
    const auto half = [](const lens::Camera& c) {
        const float up = std::tan(c.fov * std::numbers::pi_v<float> / 360);
        return std::array<float, 2>{up * c.aspect, up};
    };
    const auto frame = half(lens::Around(quest));
    const auto left = half(lens::Of(quest[0], false).camera), right = half(lens::Of(quest[1], true).camera);
    float both[4]{frame[0], frame[1], 5, 6};
    const float eyes[8]{left[0], left[1], 7, 8, right[0], right[1], 7, 8};
    const auto back = [&](std::size_t eye, std::size_t k) { return 0.4f * both[k] / eyes[4 * eye + k]; };
    CHECK(back(0, 0) > 0.49f && back(1, 0) > 0.49f);
    lens::Shade(both, eyes);
    for (const std::size_t eye : {0, 1})
        for (const std::size_t k : {0, 1}) CHECK(std::fabs(back(eye, k) - 0.4f) < 1e-5f);
    CHECK(both[2] == 5 && both[3] == 6);
}

float* g_shadeBoth = nullptr;
const float* g_shadeEyes = nullptr;

void WhatDarkensCornersIsToldOnlyWithTwoEyes() {
    for (const std::uint32_t two : {0u, 1u}) {
        std::uint32_t held[16]{};
        held[9] = two;
        g_shadeBoth = nullptr, g_shadeEyes = nullptr;
        const std::uint64_t out = Runs(
            [&](std::uint64_t) {
                stubs::Code c;
                c.Bytes({0x55, 0x48, 0x83, 0xEC, 0x40});                                  // push rbp; sub rsp, 0x40
                c.Bytes({0x48, 0xBD}), c.U64(reinterpret_cast<std::uint64_t>(held + 4));  // mov rbp, held + 0x10
                const stubs::Code shades = stubs::Shades([](float* both, const float* eyes) { g_shadeBoth = both, g_shadeEyes = eyes; });
                for (const std::uint8_t b : shades.All()) c.Bytes({b});
                return c;
            },
            {}, {0x48, 0x8D, 0x44, 0x24, 0x30, 0x48, 0x83, 0xC4, 0x40, 0x5D, 0xC3});      // lea rax, [rsp + 0x30]; add rsp, 0x40; pop rbp; ret
        CHECK(two ? reinterpret_cast<std::uint64_t>(g_shadeBoth) == out : !g_shadeBoth);
        CHECK(g_shadeEyes == (two ? reinterpret_cast<const float*>(held) : nullptr));
    }
}

// A head that turns alone moves all it sees by the same rule, however far off. The engine's matrix has that right, and what it is
// used for comes out as for a lens that sees as far to both sides: as if both places were taken from the middle of the lens.
void StillThingsMoveAsTheEyesOwnLensSeesThem() {
    const float turn = 0.02f, sine = std::sin(turn), cosine = std::cos(turn);
    for (const auto& [left, right] : {std::pair{-1.398f, 0.842f}, std::pair{-0.842f, 1.398f}, std::pair{-1.0f, 1.0f}}) {
        const float across = 2 / (right - left), middle = (left + right) / (left - right);
        const float low = -sine / across;
        float m[16] = {cosine + middle * low, 0, 0, across * sine - middle * cosine + middle * (cosine - middle * low), 0, 1, 0, 0, 0, 0, 1, 0, low, 0, 0, cosine - middle * low};
        lens::Still(m, left, right);
        for (const float side : {left, 0.0f, 0.5f, right})
            for (const float ahead : {0.5f, 200.0f}) {
                const float at[4] = {(across * side + middle + middle) * ahead, 0.3f * ahead, 0.1f, ahead};
                float was[4]{};
                for (int row = 0; row < 4; ++row)
                    for (int k = 0; k < 4; ++k) was[row] += m[4 * row + k] * at[k];
                const float truly = across * (side * cosine + sine) / (cosine - side * sine) + middle;
                CHECK(std::fabs(was[0] / was[3] - middle - truly) < 1e-5f);
                CHECK(std::fabs(was[1] / was[3] - 0.3f / (cosine - side * sine)) < 1e-5f);
            }
    }
}

void TheMouseReachesAllOfAPictureLargerThanItsWindow() {
    const SIZE window{1920, 1080}, picture{3840, 2160};
    for (const POINT at : {POINT{0, 0}, POINT{1919, 1079}, POINT{640, 900}}) {
        const POINT there = pointer::Fit(at, window, picture), back = pointer::Fit(there, picture, window);
        CHECK(there.x == at.x * 2 && there.y == at.y * 2);
        CHECK(back.x == at.x && back.y == at.y);
    }
    // A window of another shape shows the picture stretched over it.
    const POINT wide = pointer::Fit({2560, 1080}, {5120, 1440}, picture);
    CHECK(wide.x == 1920 && wide.y == 1620);
    CHECK(pointer::Fit({7, 9}, {0, 0}, picture).x == 7);
    const POINT last = pointer::FitInside({3839, 2159}, picture, window);
    CHECK(last.x == 1919 && last.y == 1079);
    CHECK(pointer::FitInside({3840, 10}, picture, window).x == 1920);

    const HWND shown = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 100, 50, 800, 600, nullptr, nullptr, nullptr, nullptr);
    CHECK(shown != nullptr);
    pointer::Picture({});
    POINT at{500, 350};
    CHECK(pointer::ToPicture(shown, &at) && at.x == 400 && at.y == 300);
    pointer::Picture({3200, 1800});
    at = {500, 350};
    CHECK(pointer::ToPicture(shown, &at) && at.x == 1600 && at.y == 900);
    CHECK(pointer::ToScreen(shown, &at) && at.x == 500 && at.y == 350);

    pointer::Picture({});
    DestroyWindow(shown);
}

BOOL WINAPI SaysSeven(HWND, LPPOINT at) {
    at->x = 7;
    return TRUE;
}

void WhatTheExeCallsIsReplaced() {
    // This exe's own, here.
    const auto real = imports::Replace("user32.dll", "ScreenToClient", &SaysSeven);
    POINT at{1, 1};
    CHECK(ScreenToClient(GetDesktopWindow(), &at) && at.x == 7);
    CHECK(imports::Replace("user32.dll", "ScreenToClient", real) == &SaysSeven);
    at = {1, 1};
    CHECK(ScreenToClient(GetDesktopWindow(), &at) && at.x != 7);
    bool refused = false;
    try {
        imports::Replace("user32.dll", "NoSuchFunction", real);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    CHECK(refused);
}

int main() {
    uht::test::Run("WhatWorksOutHowFarStillThingsMovedIsFound", [] { WhatWorksOutHowFarStillThingsMovedIsFound(); });
    uht::test::Run("WhatDarkensCornersIsFound", [] { WhatDarkensCornersIsFound(); });
    uht::test::Run("ThePlaceThatIsDarkenedIsWhereItIsInItsEye", [] { ThePlaceThatIsDarkenedIsWhereItIsInItsEye(); });
    uht::test::Run("WhatDarkensCornersIsToldOnlyWithTwoEyes", [] { WhatDarkensCornersIsToldOnlyWithTwoEyes(); });
    uht::test::Run("TheStepForStillThingsIsToldWithItsMatrixAndItsCamera", [] { TheStepForStillThingsIsToldWithItsMatrixAndItsCamera(); });
    uht::test::Run("StillThingsMoveAsTheEyesOwnLensSeesThem", [] { StillThingsMoveAsTheEyesOwnLensSeesThem(); });
    uht::test::Run("WhatTheExeCallsIsReplaced", [] { WhatTheExeCallsIsReplaced(); });
    uht::test::Run("TheMouseReachesAllOfAPictureLargerThanItsWindow", [] { TheMouseReachesAllOfAPictureLargerThanItsWindow(); });
    uht::test::Run("AmdsFrameGenerationIsNotAskedFor", [] { AmdsFrameGenerationIsNotAskedFor(); });
    uht::test::Run("AHeadsetsWideLensKeepsHowFarThingsAreSeen", [] { AHeadsetsWideLensKeepsHowFarThingsAreSeen(); });
    uht::test::Run("AHeadsetsCullingCameraKeepsHowFarThingsAreSeen", [] { AHeadsetsCullingCameraKeepsHowFarThingsAreSeen(); });
    uht::test::Run("AGameThatPlacesNoCameraIsNotDrawnForBothEyes", [] { AGameThatPlacesNoCameraIsNotDrawnForBothEyes(); });
    uht::test::Run("PlantsAreChosenFromWhereTheHeadFaces", [] { PlantsAreChosenFromWhereTheHeadFaces(); });
    uht::test::Run("OneCameraSeesAllThatBothEyesDo", [] { OneCameraSeesAllThatBothEyesDo(); });
    uht::test::Run("WhatChoosesWhatIsDrawnIsFound", [] { WhatChoosesWhatIsDrawnIsFound(); });
    uht::test::Run("EffectsForAFlatPictureAreLeftOutInAHeadset", [] { EffectsForAFlatPictureAreLeftOutInAHeadset(); });
    uht::test::Run("FrameGenerationGoesOnWhereItIsNotToRun", [] { FrameGenerationGoesOnWhereItIsNotToRun(); });
    uht::test::Run("AMarkIsOnThePanelWhereItsPlaceIsSeenThroughIt", [] { AMarkIsOnThePanelWhereItsPlaceIsSeenThroughIt(); });
    uht::test::Run("EyesOfAHeadsetWithAngledScreensAreTurnedApart", [] { EyesOfAHeadsetWithAngledScreensAreTurnedApart(); });
    uht::test::Run("AnEyeStubGoesWhereItIsSent", [] { AnEyeStubGoesWhereItIsSent(); });
    uht::test::Run("TheWindowKeepsItsSizeWhileThePictureHasOurs", [] { TheWindowKeepsItsSizeWhileThePictureHasOurs(); });
    uht::test::Run("AFramesCameraIsTheNearestPlacedOne", [] { AFramesCameraIsTheNearestPlacedOne(); });
    uht::test::Run("AnEyesLensEndsWhereTheHeadsetsDoes", [] { AnEyesLensEndsWhereTheHeadsetsDoes(); });
    uht::test::Run("TheEnginesOwnModeIsGivenBackOnlyOnceItIsOff", [] { TheEnginesOwnModeIsGivenBackOnlyOnceItIsOff(); });
    uht::test::Run("TheEnginesAnswersGoWhereItReadsThem", [] { TheEnginesAnswersGoWhereItReadsThem(); });
    uht::test::Run("TheHudsStepIsToldWithItsTextureAndItself", [] { TheHudsStepIsToldWithItsTextureAndItself(); });
    uht::test::Run("AShapeIsFoundOnlyWhereItIsAlone", [] { AShapeIsFoundOnlyWhereItIsAlone(); });
    uht::test::Run("TheAddressFileIsReadByHashAndSymbol", [] { TheAddressFileIsReadByHashAndSymbol(); });
    uht::test::Run("NamesHashAsTheGameDoes", [] { NamesHashAsTheGameDoes(); });
    uht::test::Run("TheCameraFrameConvertsBothWays", [] { TheCameraFrameConvertsBothWays(); });
    uht::test::Run("PathsParse", [] { PathsParse(); });
    uht::test::Run("TheMagnificationsAreTheMeasuredOnes", [] { TheMagnificationsAreTheMeasuredOnes(); });
    uht::test::Run("TheWeaponPassDrawsTheSightsOnTheAim", [] { TheWeaponPassDrawsTheSightsOnTheAim(); });
    uht::test::Run("TheRigTurnsAndTheCameraStays", [] { TheRigTurnsAndTheCameraStays(); });
    uht::test::Run("ValuesReadAsNumbers", [] { ValuesReadAsNumbers(); });
    uht::test::Run("TheDrawnFovIsTheSettingThroughTheZoom", [] { TheDrawnFovIsTheSettingThroughTheZoom(); });
    uht::test::Run("TheCrosshairMarginIsTheAimPointOnScreen", [] { TheCrosshairMarginIsTheAimPointOnScreen(); });
    uht::test::Run("TheMarginGateLeavesTheEnginesMovesAlone", [] { TheMarginGateLeavesTheEnginesMovesAlone(); });
    uht::test::Run("AnAimPointBehindTheViewSendsTheCrosshairOffScreen", [] { AnAimPointBehindTheViewSendsTheCrosshairOffScreen(); });
    uht::test::Run("TheMarkersAreInPixelsAndTheCarBracketsInDoubleUnits", [] { TheMarkersAreInPixelsAndTheCarBracketsInDoubleUnits(); });
    uht::test::Run("ACarBracketOnALockedTargetTakesNoneOfTheCrosshairsMove", [] { ACarBracketOnALockedTargetTakesNoneOfTheCrosshairsMove(); });
    uht::test::Run("AMountedWeaponsLockMarkerStaysOnItsTarget", [] { AMountedWeaponsLockMarkerStaysOnItsTarget(); });
    uht::test::Run("AMarkerPlacedUnlikeTheCrosshairsRootIsLeftAlone", [] { AMarkerPlacedUnlikeTheCrosshairsRootIsLeftAlone(); });
    uht::test::Run("AReticleItsGunHasNoTargetForGoesWithTheCrosshair", [] { AReticleItsGunHasNoTargetForGoesWithTheCrosshair(); });
    uht::test::Run("TheMountedWeaponsMarkersAreTheScriptsOwn", [] { TheMountedWeaponsMarkersAreTheScriptsOwn(); });
    uht::test::Run("TheSmartBracketsChannelIsTheOneTheEngineDoesNotMove", [] { TheSmartBracketsChannelIsTheOneTheEngineDoesNotMove(); });
    uht::test::Run("TheKindSwitchSaysWhichKindEachNameIs", [] { TheKindSwitchSaysWhichKindEachNameIs(); });
    uht::test::Run("TheKindSwitchReadsAJumpTable", [] { TheKindSwitchReadsAJumpTable(); });
    uht::test::Run("ThreeByteOpcodesDecode", [] { ThreeByteOpcodesDecode(); });
    uht::test::Run("ThePropertyValuePointerIsReadByWhatItDoes", [] { ThePropertyValuePointerIsReadByWhatItDoes(); });
    uht::test::Run("TheStackContextIsReadInlineOrThroughAGetter", [] { TheStackContextIsReadInlineOrThroughAGetter(); });
    uht::test::Run("TheCountBlockFreeIsWhatTheWeakReleasesCall", [] { TheCountBlockFreeIsWhatTheWeakReleasesCall(); });
    uht::test::Run("ThePublishsCallToTheParamsBuilderIsFound", [] { ThePublishsCallToTheParamsBuilderIsFound(); });
    uht::test::Run("TheShotsDirectionIsFoundAfterItsNormalise", [] { TheShotsDirectionIsFoundAfterItsNormalise(); });
    uht::test::Run("TheAimStubPeelsTheDirectionAndKeepsEverythingElse", [] { TheAimStubPeelsTheDirectionAndKeepsEverythingElse(); });
    uht::test::Run("TheAimHookRunsThroughMinHook", [] { TheAimHookRunsThroughMinHook(); });
    uht::test::Run("uht::red::profile_tests::Run", [] { uht::red::profile_tests::Run(); });
    uht::test::Run("uht::red::lean_tests::Run", [] { uht::red::lean_tests::Run(); });
    return uht::test::Tally();
}
