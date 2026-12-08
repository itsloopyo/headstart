// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

#include "addresses.h"
#include "check.h"
#include "crosshair_place.h"
#include "kind_switch.h"
#include "red_frame.h"
#include "red_path.h"
#include "red_value.h"
#include "rtti.h"
#include "weapon_view.h"

namespace uht::red::profile_tests {
void Run();
}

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
    CHECK(refused(narrow, "does not widen the kind"));
    std::vector<std::uint8_t> direct = code;
    direct[6] = 0x90, direct[7] = 0x90, direct[8] = 0x90;
    CHECK(refused(direct, "no call through the type's vtable"));
    std::vector<std::uint8_t> strange = code;
    strange[25] = 0x31, strange[26] = 0xC9;  // xor ecx, ecx
    CHECK(refused(strange, "an instruction it was not seen with at 0x1019"));
    std::vector<std::uint8_t> away = code;
    away[22] = 0x70;  // ja past the end
    CHECK(refused(away, "jumps out of its function"));
}

}  // namespace

int main() {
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
    uht::test::Run("TheSmartBracketsChannelIsTheOneTheEngineDoesNotMove", [] { TheSmartBracketsChannelIsTheOneTheEngineDoesNotMove(); });
    uht::test::Run("TheKindSwitchSaysWhichKindEachNameIs", [] { TheKindSwitchSaysWhichKindEachNameIs(); });
    uht::test::Run("uht::red::profile_tests::Run", [] { uht::red::profile_tests::Run(); });
    return uht::test::Tally();
}
