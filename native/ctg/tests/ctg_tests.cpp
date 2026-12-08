// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <string>

#include "check.h"
#include "held.h"
#include "profile.h"
#include "reticle.h"

using namespace uht::ctg;

namespace {

const char* const kGame = "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\nengine = \"ctg\"\nanticheat = []\n";

bool Refused(const std::string& text) {
    try {
        profile::Parse(text, "g.toml");
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

void AProfileWithTheGameAloneIsRead() {
    const profile::Profile p = profile::Parse(kGame, "g.toml");
    CHECK(p.name == "G" && p.anticheat && p.anticheat->empty());
}

// The backend reads nothing by path and has no near clip, lean collision or
// GameFov, so a profile that asks for them is refused rather than read and ignored.
void WhatTheBackendDoesNotDoIsRefused() {
    const std::string game = kGame;
    CHECK(Refused(game + "[first_person]\nnear_clip_m = 0.05\n"));
    CHECK(Refused(game + "[collision]\nenabled = true\n"));
    CHECK(Refused(game + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n"));
    CHECK(Refused(game + "[ads]\naiming = \"a.b\"\n"));
    CHECK(Refused(game + "[view]\nkeep_game_fov = \"framed\"\n"));
}


void FirstPersonTakesAnEyeOffsetAndAKey() {
    const profile::Profile p = profile::Parse(std::string(kGame) + "[first_person]\neye_offset_m = [0.0, 0.08, 1]\n[hotkeys]\nfirst_person = \"F9\"\n", "g.toml");
    CHECK(p.firstPerson && p.firstPerson->eyeOffsetM[1] == 0.08 && p.firstPerson->eyeOffsetM[2] == 1.0 && p.firstPerson->key == "F9");
    CHECK(Refused(std::string(kGame) + "[first_person]\neye_offset_m = [0.0, 0.08]\n"));
    CHECK(Refused(std::string(kGame) + "[first_person]\neye_offset_m = [0.0, 1.5, 0.1]\n"));
    CHECK(Refused(std::string(kGame) + "[first_person]\neye_offset_m = [0.0, \"up\", 0.1]\n"));
    CHECK(Refused(std::string(kGame) + "[hotkeys]\nfirst_person = \"F9\"\n"));
}

void ThePoseAppliesInPlay() { CHECK(held::For({}, false).empty()); }

void PausePhotoModeAndACinematicHoldIt() {
    held::State s;
    s.pauseCount = 1;
    CHECK(held::For(s, false).find("paused") != std::string::npos);
    s = {};
    s.photoMode = 1;
    CHECK(held::For(s, false).find("photo mode") != std::string::npos);
    s = {};
    s.cinematicPlayer = 0x1000;
    s.cinematicPlaying = std::uint8_t{1};
    CHECK(held::For(s, false).find("cinematic") != std::string::npos);
    // A cinematic player that is set but not playing is play.
    s.cinematicPlaying = std::uint8_t{0};
    CHECK(held::For(s, false).empty());
    // A set player whose state does not read holds the pose.
    s.cinematicPlaying.reset();
    CHECK(!held::For(s, false).empty());
}

// CutsceneTracking lifts the cinematic hold and nothing else.
void CutsceneTrackingLiftsTheCinematicAlone() {
    held::State s;
    s.cinematicPlayer = 0x1000;
    s.cinematicPlaying = std::uint8_t{1};
    CHECK(held::For(s, true).empty());
    s = {};
    s.pauseCount = 2;
    CHECK(!held::For(s, true).empty());
    s = {};
    s.photoMode = 1;
    CHECK(!held::For(s, true).empty());
}

// The override wins while above 0; else the camera's own FOV, no wider than the copy's clamp.
void TheFovIsTheOneTheCopyDrawsAt() {
    CHECK(held::DrawnFov(0, 70, 179) == 70.0f);
    CHECK(held::DrawnFov(0, 200, 179) == 179.0f);
    CHECK(held::DrawnFov(30, 70, 179) == 30.0f);
    CHECK(held::DrawnFov(-1, 70, 179) == 70.0f);
}

// The copy leaves the render camera's rows alone unless x, y and z of every row are finite.
void RowsThatAreNotFiniteAreNotCopied() {
    float rows[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    CHECK(held::RowsCopied(rows));
    rows[0][3] = std::numeric_limits<float>::quiet_NaN();
    CHECK(held::RowsCopied(rows));
    rows[2][1] = std::numeric_limits<float>::infinity();
    CHECK(!held::RowsCopied(rows));
}

void TheCrosshairIsPlacedByAReticleSection() {
    CHECK(!profile::Parse(kGame, "g.toml").reticle);
    const profile::Profile p = profile::Parse(std::string(kGame) + "[reticle]\n", "g.toml");
    CHECK(p.reticle && p.reticle->distanceCm == 10000.0);
    CHECK(profile::Parse(std::string(kGame) + "[reticle]\ndistance_m = 30\n", "g.toml").reticle->distanceCm == 3000.0);
    CHECK(Refused(std::string(kGame) + "[reticle]\ndistance_m = 0\n"));
    CHECK(Refused(std::string(kGame) + "[reticle]\nname = \"x\"\n"));
}

// The canvas as SaintsRow.exe and SaintsRow_DX12.exe read it (discover.h Reticle).
found::Reticle Canvas() {
    found::Reticle r;
    r.canvasWidth = 1920;
    r.canvasHeight = 1080;
    r.narrowBelow = 1.76778f;
    r.wideAbove = 1.78778f;
    r.yScale = -0.5f;
    return r;
}

constexpr double kDegrees = 3.14159265358979323846 / 180.0;
constexpr float kNoMove[3] = {0, 0, 0};

struct Turn {
    float m[3][3];
};

// The drawn view turned right by `yaw` and up by `pitch` degrees from the clean one,
// each drawn row along the clean rows.
Turn Turned(double yaw, double pitch) {
    const double cy = std::cos(yaw * kDegrees), sy = std::sin(yaw * kDegrees), cp = std::cos(pitch * kDegrees), sp = std::sin(pitch * kDegrees);
    const double right[3] = {cy, 0, -sy};
    const double up[3] = {-sy * sp, cp, -cy * sp};
    const double forward[3] = {sy * cp, sp, cy * cp};
    Turn t;
    for (int j = 0; j < 3; ++j) {
        t.m[0][j] = static_cast<float>(right[j]);
        t.m[1][j] = static_cast<float>(up[j]);
        t.m[2][j] = static_cast<float>(forward[j]);
    }
    return t;
}

bool Near(double a, double b) { return std::fabs(a - b) < 0.05; }

// At 16:9 and wider, the canvas is 1080 units tall and as wide as the screen's shape
// makes it, and the FOV is the vertical one, so a turn puts the shot the same number of
// units from the middle at 16:9, 21:9 and 32:9: 540 units for each tangent of half the FOV.
void AHeadTurnPutsTheCrosshairOnTheShotAtEveryWideShape() {
    const found::Reticle c = Canvas();
    const double perTan = 540.0 / std::tan(25 * kDegrees);
    const double screens[][2] = {{1920, 1080}, {2560, 1440}, {3440, 1440}, {5120, 1440}};
    for (const auto& s : screens) {
        std::string why;
        const auto still = reticle::Place(Turned(0, 0).m, kNoMove, 100, 50, s[0], s[1], c, why);
        CHECK(still && still->x == 0 && still->y == 0);
        // Turned right, the shot is left of the drawn middle; up, it is below (the canvas's y is down).
        const auto right = reticle::Place(Turned(10, 0).m, kNoMove, 100, 50, s[0], s[1], c, why);
        CHECK(right && Near(right->x, -perTan * std::tan(10 * kDegrees)) && Near(right->y, 0));
        const auto up = reticle::Place(Turned(0, 10).m, kNoMove, 100, 50, s[0], s[1], c, why);
        CHECK(up && Near(up->x, 0) && Near(up->y, perTan * std::tan(10 * kDegrees)));
        const auto left = reticle::Place(Turned(-20, 0).m, kNoMove, 100, 50, s[0], s[1], c, why);
        CHECK(left && Near(left->x, perTan * std::tan(20 * kDegrees)));
    }
}

// Narrower than the canvas, the game keeps 16:9's horizontal FOV, shrinks its clip space
// by the screen's shape over 16:9 and heightens the canvas to the screen's shape
// (SaintsRow_DX12.exe +0x13B71D0, +0x1B15910 and the placement's canvas).
void ANarrowScreenIsPlacedAsTheGameDoes() {
    const found::Reticle c = Canvas();
    const double shape = 1.6, base = 1920.0 / 1080.0, t = std::tan(25 * kDegrees), turn = std::tan(10 * kDegrees);
    std::string why;
    const auto right = reticle::Place(Turned(10, 0).m, kNoMove, 100, 50, 1920, 1200, c, why);
    CHECK(right && Near(right->x, -960 * (turn / (shape * t * base / shape)) * (shape / base)));
    const auto up = reticle::Place(Turned(0, 10).m, kNoMove, 100, 50, 1920, 1200, c, why);
    CHECK(up && Near(up->y, 0.5 * (1920 / shape) * (turn / (t * base / shape)) * (shape / base)));
}

// The shot goes down the clean camera's middle, so with the eye moved right it is that
// far to the left at the distance it is taken to hit.
void ALeanMovesTheCrosshairByTheShotsParallax() {
    const found::Reticle c = Canvas();
    const float right[3] = {0.1f, 0, 0};
    std::string why;
    const auto at = reticle::Place(Turned(0, 0).m, right, 10, 50, 1920, 1080, c, why);
    CHECK(at && Near(at->x, -540.0 / std::tan(25 * kDegrees) * 0.01) && Near(at->y, 0));
    // Moved 2 m ahead as well, the point is 8 m from the eye, so the same lean shows more.
    const float aheadAndRight[3] = {0.1f, 0, 2};
    const auto nearer = reticle::Place(Turned(0, 0).m, aheadAndRight, 10, 50, 1920, 1080, c, why);
    CHECK(nearer && Near(nearer->x, -540.0 / std::tan(25 * kDegrees) * 0.1 / 8));
}

// Off the screen the crosshair stays at its edge, as the game holds a projected point.
void AShotOffTheScreenIsHeldAtItsEdge() {
    std::string why;
    const auto at = reticle::Place(Turned(80, 0).m, kNoMove, 100, 50, 1920, 1080, Canvas(), why);
    CHECK(at && Near(at->x, -960));
}

void APointThatCannotBePlacedSaysWhy() {
    const found::Reticle c = Canvas();
    std::string why;
    CHECK(!reticle::Place(Turned(180, 0).m, kNoMove, 100, 50, 1920, 1080, c, why) && why.find("ahead") != std::string::npos);
    why.clear();
    CHECK(!reticle::Place(Turned(0, 0).m, kNoMove, 100, 50, 0, 1080, c, why) && why.find("screen") != std::string::npos);
    why.clear();
    CHECK(!reticle::Place(Turned(0, 0).m, kNoMove, 100, 0, 1920, 1080, c, why) && why.find("FOV") != std::string::npos);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "ctg_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("AProfileWithTheGameAloneIsRead", [] { AProfileWithTheGameAloneIsRead(); });
    uht::test::Run("WhatTheBackendDoesNotDoIsRefused", [] { WhatTheBackendDoesNotDoIsRefused(); });
    uht::test::Run("FirstPersonTakesAnEyeOffsetAndAKey", [] { FirstPersonTakesAnEyeOffsetAndAKey(); });
    uht::test::Run("ThePoseAppliesInPlay", [] { ThePoseAppliesInPlay(); });
    uht::test::Run("PausePhotoModeAndACinematicHoldIt", [] { PausePhotoModeAndACinematicHoldIt(); });
    uht::test::Run("CutsceneTrackingLiftsTheCinematicAlone", [] { CutsceneTrackingLiftsTheCinematicAlone(); });
    uht::test::Run("TheFovIsTheOneTheCopyDrawsAt", [] { TheFovIsTheOneTheCopyDrawsAt(); });
    uht::test::Run("RowsThatAreNotFiniteAreNotCopied", [] { RowsThatAreNotFiniteAreNotCopied(); });
    uht::test::Run("TheCrosshairIsPlacedByAReticleSection", [] { TheCrosshairIsPlacedByAReticleSection(); });
    uht::test::Run("AHeadTurnPutsTheCrosshairOnTheShotAtEveryWideShape", [] { AHeadTurnPutsTheCrosshairOnTheShotAtEveryWideShape(); });
    uht::test::Run("ANarrowScreenIsPlacedAsTheGameDoes", [] { ANarrowScreenIsPlacedAsTheGameDoes(); });
    uht::test::Run("ALeanMovesTheCrosshairByTheShotsParallax", [] { ALeanMovesTheCrosshairByTheShotsParallax(); });
    uht::test::Run("AShotOffTheScreenIsHeldAtItsEdge", [] { AShotOffTheScreenIsHeldAtItsEdge(); });
    uht::test::Run("APointThatCannotBePlacedSaysWhy", [] { APointThatCannotBePlacedSaysWhy(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
