// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "body_logic.h"
#include "check.h"
#include "markers_logic.h"
#include "profile.h"
#include "red_math.h"
#include "script_code.h"

using namespace uht::red3;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;
using uht::test::Throws;

namespace {

namespace cu = ::cameraunlock::unreal;

Vec3 SharedAxis(const Rot& r, double x, double y, double z) {
    const cu::FVector v = cu::QuatRotateVec(cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll), cu::FVector{x, y, z});
    return {v.X, v.Y, v.Z};
}

bool Same(const Vec3& a, const Vec3& b, double tol = 1e-9) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

// The camera's angles turned into the shared frame point its forward, right
// and up where AxesOf's rows do, with roll, pitch and yaw at once.
void TheAnglesTurnTheSameAxes() {
    const Euler cases[] = {{0, 0, 0}, {0, 0, 90}, {0, 30, 0}, {20, 0, 0}, {15, -35, 140}, {-40, 60, -75}, {170, 10, 200}};
    for (const Euler& e : cases) {
        const Axes red = AxesOf(e);
        const Rot shared = ToSharedRot(e);
        CHECK(Same(ToSharedDirection(red.forward), SharedAxis(shared, 1, 0, 0)));
        CHECK(Same(ToSharedDirection(red.right), SharedAxis(shared, 0, 1, 0)));
        CHECK(Same(ToSharedDirection(red.up), SharedAxis(shared, 0, 0, 1)));
    }
}

// Positive yaw turns left in the game and right in the shared frame; pitch up
// is up in both; roll takes the right side down in both.
void TheSignsAreTheGamesOwn() {
    CHECK(Same(ToSharedDirection(AxesOf({0, 0, 90}).forward), {0, -1, 0}));
    CHECK(Near(ToSharedRot({0, 0, 90}).yaw, -90));
    CHECK(Near(ToSharedRot({0, 25, 0}).pitch, 25));
    CHECK(AxesOf({30, 0, 0}).right.z < 0);
    CHECK(Near(ToSharedRot({30, 0, 0}).roll, 30));
}

void PointsAndAnglesGoBothWays() {
    const V3 p{1.5, -2.25, 3.0};
    const Vec3 s = ToSharedPoint(p);
    CHECK(Near(s.x, -225) && Near(s.y, 150) && Near(s.z, 300));
    const V3 back = FromSharedPoint(s);
    CHECK(Near(back.x, p.x) && Near(back.y, p.y) && Near(back.z, p.z));
    const Euler e{12, -34, 56};
    const Euler round = FromSharedRot(ToSharedRot(e));
    CHECK(Near(round.roll, e.roll) && Near(round.pitch, e.pitch) && Near(round.yaw, e.yaw));
}

void TheEyeOffsetFollowsTheHeading() {
    const double ahead[3] = {0, 0, 1};
    const V3 a = AlongHeading({0, 0, 0}, 0, ahead);
    CHECK(Near(a.x, 0) && Near(a.y, 1) && Near(a.z, 0));
    const V3 b = AlongHeading({0, 0, 0}, 90, ahead);
    CHECK(Near(b.x, -1, 1e-12) && Near(b.y, 0, 1e-12));
    const double rightUp[3] = {1, 0.5, 0};
    const V3 c = AlongHeading({1, 1, 1}, 0, rightUp);
    CHECK(Near(c.x, 2) && Near(c.y, 1) && Near(c.z, 1.5));
}

const char* const kHead = "schema = 1\n[game]\nname = \"x\"\nexe = \"x.exe\"\nengine = \"red3\"\nanticheat = []\n";

void TheProfileReadsFirstPerson() {
    const profile::Profile p = profile::Parse(std::string(kHead) +
                                                  "[first_person]\neye_offset_m = [0, 0.1, 0.2]\nfov = 70\nnear_clip_m = 0.04\n"
                                                  "[hotkeys]\nfirst_person = \"F9\"\n[collision]\nradius_cm = 20\n",
                                              "x.toml");
    CHECK(p.firstPerson.has_value());
    CHECK(Near(p.firstPerson->eyeOffsetM[2], 0.2) && Near(p.firstPerson->fov, 70) && Near(p.firstPerson->nearClipM, 0.04));
    CHECK(p.firstPerson->key == "F9");
    CHECK(Near(p.collision.radiusCm, 20));
}

// A native's parameters as compiled script hands them over: the copying code
// byte and four bytes, low byte first, for each one given, code 0 for one
// left out, and one more byte for the native to step over at the end.
void ParametersAreWrittenAsScriptWritesThem() {
    using script::Arg;
    const std::vector<std::uint8_t> none = script::ParameterCode(8, {});
    CHECK(none == std::vector<std::uint8_t>{0});
    const std::vector<std::uint8_t> code = script::ParameterCode(8, {Arg::Bits(0x11223344), Arg::LeftOut(), Arg::Float(1.0f)});
    CHECK((code == std::vector<std::uint8_t>{8, 0x44, 0x33, 0x22, 0x11, 0, 8, 0x00, 0x00, 0x80, 0x3F, 0}));
    script::CopyFourCodes eight{}, nine{}, both{};
    eight[8] = true;
    nine[9] = true;
    both[4] = both[8] = true;
    CHECK(script::IsConstant(code.data(), eight, 0x11223344));
    CHECK(!script::IsConstant(code.data(), eight, 0x11223345));
    CHECK(!script::IsConstant(code.data(), nine, 0x11223344));
    CHECK(script::IsConstant(code.data(), both, 0x11223344));
    CHECK(script::IsConstant(code.data() + 6, eight, 0x3F800000) && !script::IsConstant(code.data() + 6, eight, 0x3F800001));
}

void HeadingsStayWithinAHalfTurn() {
    CHECK(Near(script::Heading(0), 0) && Near(script::Heading(90), 90) && Near(script::Heading(-90), -90));
    CHECK(Near(script::Heading(270), -90) && Near(script::Heading(-270), 90));
    CHECK(Near(script::Heading(180), 180) && Near(script::Heading(-180), 180) && Near(script::Heading(540), 180));
    CHECK(Near(script::Heading(725), 5) && Near(script::Heading(-365), -5));
}

// The body is held only from the eye in a state the profile names, and only
// while the game has no movement adjustment of its own running.
void TheBodyIsHeldOnlyWhileTheGameSteersNothing() {
    CHECK(body::Holds(true, {0, 0}, 0, 5000) && body::Holds(true, {1, 0}, body::kLocomotionMs, body::kLetGoMs));
    CHECK(!body::Holds(true, {0, 1}, 0, 5000) && !body::Holds(true, {1, 2}, 0, 5000));
    CHECK(!body::Holds(false, {0, 0}, 0, 5000) && !body::Holds(false, {1, 0}, 0, 5000));
    CHECK(!body::Holds(true, {0, 0}, body::kLocomotionMs + 1, 5000));
    CHECK(!body::Holds(true, {0, 0}, 0, body::kLetGoMs - 1));
}

// He moves the way the scripts ask while they ask for any speed, and is
// locked onto his own facing while they ask for none.
void TheMovementIsLockedOntoTheKeysHeading() {
    CHECK(Near(body::MoveHeading(1.0f, 270.0f, 15.0f), -90));
    CHECK(Near(body::MoveHeading(0.4f, 90.0f, 15.0f), 90));
    CHECK(Near(body::MoveHeading(0.0f, 270.0f, 15.0f), 15));
}

// Walking back, the body is turned a little to one side of the view and kept
// there while the keys' heading wobbles across straight behind, so the side
// the move is on, seen from the body, holds while the keys stay within 3
// degrees of straight behind. Further out on the far side it flips.
void TheWalkBackKeepsOneSide() {
    int side = 0;
    CHECK(Near(body::BodyHeading(1.0f, 105.0f, 15.0f, side), 15) && side == 0);
    CHECK(Near(body::BodyHeading(0.0f, 195.0f, 15.0f, side), 15) && side == 0);
    CHECK(Near(body::BodyHeading(1.0f, 194.9f, 15.0f, side), 18) && side == 1);
    for (const float asked : {195.1f, 195.0f, 194.8f, 192.5f, 197.5f, 191.2f}) {
        const float turned = body::BodyHeading(1.0f, asked, 15.0f, side);
        CHECK(Near(turned, 18) && script::Heading(static_cast<double>(asked) - turned) > 0);
    }
    CHECK(script::Heading(198.9 - body::BodyHeading(1.0f, 198.9f, 15.0f, side)) < 0 && side == 1);
    CHECK(Near(body::BodyHeading(1.0f, 190.0f, 15.0f, side), 15) && side == 0);
    CHECK(Near(body::BodyHeading(1.0f, 195.1f, 15.0f, side), 12) && side == -1);
    for (const float asked : {194.8f, 195.3f, 197.9f, 192.1f}) {
        const float turned = body::BodyHeading(1.0f, asked, 15.0f, side);
        CHECK(Near(turned, 12) && script::Heading(static_cast<double>(asked) - turned) < 0);
    }
    CHECK(Near(body::BodyHeading(0.0f, 195.0f, 15.0f, side), 15) && side == 0);
}

void TheProfileReadsTheFaceViewKeys() {
    const std::string fp = std::string(kHead) + "[first_person]\n";
    const profile::Profile bare = profile::Parse(fp + "near_clip_m = 0.04\n", "x.toml");
    CHECK(bare.firstPerson && !bare.firstPerson->faceView);
    const profile::Profile walk = profile::Parse(fp + "face_view_in = [\"Exploration\", \"CombatSteel\"]\nwalk_ahead = \"actorMoveDirection\"\n", "x.toml");
    CHECK(walk.firstPerson->faceView && walk.firstPerson->faceView->states == std::vector<std::string>({"Exploration", "CombatSteel"}));
    CHECK(walk.firstPerson->faceView->walkAhead == "actorMoveDirection");
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = [\"Exploration\"]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = []\nwalk_ahead = \"actorMoveDirection\"\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = [\"Exploration\"]\nwalk_ahead = 1\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = [\"Exploration\"]\nwalk_ahead = \"actorMoveDirection\"\nface_view = 1\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "walk_ahead = \"actorMoveDirection\"\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = [\"Exploration\"]\nwalk_ahead = \"\"\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = [\"Exploration\", \"Exploration\"]\nwalk_ahead = \"actorMoveDirection\"\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = [\"\"]\nwalk_ahead = \"actorMoveDirection\"\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = \"Exploration\"\nwalk_ahead = \"actorMoveDirection\"\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(fp + "face_view_in = [1]\nwalk_ahead = \"actorMoveDirection\"\n", "x.toml"); }));
}

// The game's camera sees the swapped point where the drawn view sees the real
// one: the same distance ahead, the same share of the view to the right and
// up, at each view's own FOV.
void AMarkerIsSeenWhereTheDrawnViewSeesIt() {
    using markers::Camera;
    const auto ahead = [](const Camera& c, const V3& p) {
        const Axes a = AxesOf(c.angles);
        return (p.x - c.at.x) * a.forward.x + (p.y - c.at.y) * a.forward.y + (p.z - c.at.z) * a.forward.z;
    };
    const auto share = [&](const Camera& c, const V3& p, bool up) {
        const Axes a = AxesOf(c.angles);
        const V3& axis = up ? a.up : a.right;
        const double side = (p.x - c.at.x) * axis.x + (p.y - c.at.y) * axis.y + (p.z - c.at.z) * axis.z;
        return side / (ahead(c, p) * std::tan(c.fovY * kDegToRad / 2));
    };
    const Camera clean{{10, 20, 3}, {0, -5, 40}, 60};
    const Camera drawn{{10.1, 20.2, 3.05}, {8, 12, 65}, 75};
    const V3 point{4, 31, 5};
    const V3 seen = markers::ThroughDrawn(clean, drawn, point);
    CHECK(Near(ahead(clean, seen), ahead(drawn, point)));
    CHECK(Near(share(clean, seen, false), share(drawn, point, false)) && Near(share(clean, seen, true), share(drawn, point, true)));
    CHECK(ahead(drawn, point) > 0);

    const V3 behind{16, 9, 3};
    CHECK(ahead(drawn, behind) < 0 && ahead(clean, markers::ThroughDrawn(clean, drawn, behind)) < 0);

    const V3 whole = markers::Whole(8, 62, 10, 2);
    CHECK(Near(whole.x, 4) && Near(whole.y, 31) && Near(whole.z, 5));
    const V3 same = markers::ThroughDrawn(clean, clean, point);
    CHECK(Near(same.x, point.x) && Near(same.y, point.y) && Near(same.z, point.z));

    // A head turned 25 degrees left of a level camera looking along +y puts a
    // point straight ahead of the camera to the right of the view's middle.
    const Camera level{{0, 0, 0}, {0, 0, 0}, 60};
    const Camera turned{{0, 0, 0}, {0, 0, 25}, 60};
    CHECK(share(turned, {0, 10, 0}, false) > 0.5 && Near(share(level, markers::ThroughDrawn(level, turned, {0, 10, 0}), false), share(turned, {0, 10, 0}, false)));
}

void TheProfileReadsMarkers() {
    const profile::Profile none = profile::Parse(kHead, "x.toml");
    CHECK(!none.markers);
    const profile::Profile p = profile::Parse(std::string(kHead) + "[markers]\ndrawn_view_for = [\"GetBaseScreenPosition\", \"WorldToScreen\"]\n", "x.toml");
    CHECK(p.markers && p.markers->functions == std::vector<std::string>({"GetBaseScreenPosition", "WorldToScreen"}));
    CHECK(p.markers->keptFunctions.empty());
    const std::string m = std::string(kHead) + "[markers]\ndrawn_view_for = [\"A\"]\n";
    CHECK(profile::Parse(m + "game_camera_inside = [\"B\", \"C\"]\n", "x.toml").markers->keptFunctions == std::vector<std::string>({"B", "C"}));
    CHECK(Throws([&] { profile::Parse(m + "game_camera_inside = [\"A\"]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(m + "game_camera_inside = [\"B\", \"B\"]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(m + "game_camera_inside = [\"\"]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(m + "game_camera_inside = [\"1\", \"2\", \"3\", \"4\", \"5\", \"6\", \"7\", \"8\", \"9\"]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(std::string(kHead) + "[markers]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(std::string(kHead) + "[markers]\ndrawn_view_for = []\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(std::string(kHead) + "[markers]\ndrawn_view_for = [\"\"]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(std::string(kHead) + "[markers]\ndrawn_view_for = [\"A\", \"A\"]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(std::string(kHead) + "[markers]\ndrawn_view_for = [1]\n", "x.toml"); }));
    CHECK(Throws([&] { profile::Parse(std::string(kHead) + "[markers]\ndrawn_view_for = [\"A\"]\nthrough = 1\n", "x.toml"); }));
}

void TheProfileRefusesWhatItCannotRead() {
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[hotkeys]\nfirst_person = \"F9\"\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\neye_offset_m = [0, 2, 0]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[first_person]\nhide = [1]\n", "x.toml"); }));
    CHECK(Throws([] { profile::Parse(std::string(kHead) + "[game2]\n", "x.toml"); }));
}

// A camera reads as one only with every field finite and in range; the
// bounds themselves are out.
void ACameraReadsAsOneOnlyInRange() {
    const V3 at{1, 2, 3};
    const Euler angles{5, -10, 120};
    CHECK(ReadsAsCamera(at, angles, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera({std::nan(""), 2, 3}, angles, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera({1, 2, INFINITY}, angles, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera(at, {5, std::nan(""), 120}, 60, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera(at, angles, 1, 16.0 / 9, 0.2) && !ReadsAsCamera(at, angles, 179, 16.0 / 9, 0.2));
    CHECK(ReadsAsCamera(at, angles, 1.01, 16.0 / 9, 0.2) && ReadsAsCamera(at, angles, 178.9, 16.0 / 9, 0.2));
    CHECK(!ReadsAsCamera(at, angles, 60, 0.1, 0.2) && !ReadsAsCamera(at, angles, 60, 10, 0.2));
    CHECK(!ReadsAsCamera(at, angles, 60, 16.0 / 9, 0) && !ReadsAsCamera(at, angles, 60, 16.0 / 9, 100));
    CHECK(ReadsAsCamera(at, angles, 60, 16.0 / 9, 99.9));
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "red3_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheAnglesTurnTheSameAxes", [] { TheAnglesTurnTheSameAxes(); });
    uht::test::Run("TheSignsAreTheGamesOwn", [] { TheSignsAreTheGamesOwn(); });
    uht::test::Run("PointsAndAnglesGoBothWays", [] { PointsAndAnglesGoBothWays(); });
    uht::test::Run("TheEyeOffsetFollowsTheHeading", [] { TheEyeOffsetFollowsTheHeading(); });
    uht::test::Run("ACameraReadsAsOneOnlyInRange", [] { ACameraReadsAsOneOnlyInRange(); });
    uht::test::Run("TheProfileReadsFirstPerson", [] { TheProfileReadsFirstPerson(); });
    uht::test::Run("TheProfileReadsTheFaceViewKeys", [] { TheProfileReadsTheFaceViewKeys(); });
    uht::test::Run("TheProfileReadsMarkers", [] { TheProfileReadsMarkers(); });
    uht::test::Run("AMarkerIsSeenWhereTheDrawnViewSeesIt", [] { AMarkerIsSeenWhereTheDrawnViewSeesIt(); });
    uht::test::Run("ParametersAreWrittenAsScriptWritesThem", [] { ParametersAreWrittenAsScriptWritesThem(); });
    uht::test::Run("HeadingsStayWithinAHalfTurn", [] { HeadingsStayWithinAHalfTurn(); });
    uht::test::Run("TheBodyIsHeldOnlyWhileTheGameSteersNothing", [] { TheBodyIsHeldOnlyWhileTheGameSteersNothing(); });
    uht::test::Run("TheMovementIsLockedOntoTheKeysHeading", [] { TheMovementIsLockedOntoTheKeysHeading(); });
    uht::test::Run("TheWalkBackKeepsOneSide", [] { TheWalkBackKeepsOneSide(); });
    uht::test::Run("TheProfileRefusesWhatItCannotRead", [] { TheProfileRefusesWhatItCannotRead(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
