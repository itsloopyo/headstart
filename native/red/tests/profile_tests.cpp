// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <vector>
#include <string>
#include <string_view>

#include "check.h"
#include "mark_stops.h"
#include "profile.h"
#include "poses.h"
#include "vr/standing.h"

namespace uht::red::profile_tests {
namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

std::wstring Wide(const wchar_t* s) { return s; }

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"red\"\nanticheat = []\n";

void UnknownKeysAndBadPathsAreRefused() {
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 8\n", "radius"));
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"pawn.bIsDead\"\n", "not bb, player_bb, system or player"));
    CHECK(ThrowsWith(kGame + "[ads]\naiming = \"system.X.Y\"\n", "ends in ()"));
    // The crosshair's trace is the backend's own; a [reticle] distance would do nothing.
    CHECK(ThrowsWith(kGame + "[reticle]\ndistance_m = 50\n", "reticle"));
    const profile::Profile p = profile::Parse(kGame + "[collision]\nradius_cm = 12\n", "test.toml");
    CHECK(p.collision.enabled && p.collision.radiusCm == 12.0);
    // No seat named: the engine's groups everywhere.
    CHECK(profile::LeanGroupsFor(p.lean, true) == profile::LeanGroupsFor(p.lean, false));
    CHECK(profile::LeanGroupsFor(p.lean, false).size() == 4);
    CHECK(ThrowsWith(kGame + "[collision]\nseated_groups = [\"Static\"]\n", "go together"));
    CHECK(ThrowsWith(kGame + "[collision]\nseated_when = \"bb.A.B\"\n", "go together"));
    CHECK(ThrowsWith(kGame + "[collision]\nseated_unless = \"bb.A.B\"\n", "needs seated_when"));
    CHECK(ThrowsWith(kGame + "[collision]\ngroups = []\n", "at least one"));
    CHECK(ThrowsWith(kGame + "[collision]\nseated_groups = []\n", "at least one"));
    CHECK(ThrowsWith(kGame + "[collision]\ngroups = \"Static\"\n", "list of names"));
    CHECK(ThrowsWith(kGame + "[collision]\ngroups = [\"Static\"]\nseated = \"x\"\n", "seated"));
    {
        const profile::Profile q = profile::Parse(kGame + "[collision]\ngroups = [\"Static\", \"Terrain\"]\n"
                                                          "seated_when = [\"bb.A.B\", \"player.IsX()\"]\nseated_groups = [\"Static\"]\n",
                                                  "test.toml");
        CHECK(profile::LeanGroupsFor(q.lean, false) == std::vector<std::string>({"Static", "Terrain"}));
        CHECK(profile::LeanGroupsFor(q.lean, true) == std::vector<std::string>({"Static"}));
        CHECK(q.lean.seatedWhen.size() == 2 && q.lean.seatedUnless.empty());
    }
    CHECK(ThrowsWith(kGame + "[collision]\ngroups = [\"\"]\n", "empty group name"));
    CHECK(ThrowsWith(kGame + "[collision]\nseated_when = \"pawn.X\"\nseated_groups = [\"Static\"]\n", "not bb, player_bb"));
}

// What is met where along the line in the made-up street, by the game's names. A cast that begins inside a thing meets it there.
struct Thing {
    double from, to;
    std::vector<std::string_view> in;
};
std::optional<double> MarkAt(const std::optional<game::Along>& vehicle, const std::vector<Thing>& street) {
    const auto cast = [&](std::string_view name, double from, double to) {
        std::optional<double> at;
        for (const Thing& t : street) {
            if (!std::ranges::count(t.in, name) || std::max(from, to) < t.from || std::min(from, to) > t.to) continue;
            const double meets = std::clamp(from, t.from, t.to);
            if (!at || std::fabs(meets - from) < std::fabs(*at - from)) at = meets;
        }
        return at;
    };
    return game::MarkAlong(vehicle.has_value(), game::PastOwn(vehicle, cast), [&](const game::MarkStop& stop) { return cast(stop.name, stop.fromM, 1000); });
}

void TheMarkLiesOnWhatAShotStopsOn() {
    const std::optional<game::Along> onFoot;
    const game::Along inside{0.5, 4}, beside{0.4, 1.3}, behind{6, 10}, over{1.5, std::nullopt};
    const Thing self{0, 0.6, {"Player", "Bullet logic"}}, person{5, 5.4, {"NPCCollision", "Bullet logic"}}, wall{20, 21, {"Static", "Bullet logic"}};
    CHECK(MarkAt(onFoot, {self, wall}) == 20.0);
    CHECK(MarkAt(onFoot, {self, person, wall}) == 5.0);
    // Someone in the player's face is met, and the player is not.
    CHECK(MarkAt(onFoot, {self, {0.8, 1.2, {"NPCCollision", "Bullet logic"}}, wall}) == 0.8);
    CHECK(MarkAt(onFoot, {self, {0.3, 0.4, {"Static", "Bullet logic"}}, wall}) == 0.3);
    CHECK(MarkAt(onFoot, {self, {2, 100, {"Terrain"}}}) == 2.0);
    // From a seat it is on what is past the player's own vehicle, ahead or close beside its window.
    const Thing own{0, 2.8, {"Vehicle", "Bullet logic"}}, door{0, 0.7, {"Vehicle", "Bullet logic"}}, car{15, 19, {"Vehicle", "Bullet logic"}};
    CHECK(MarkAt(inside, {self, own, car, wall}) == 15.0);
    CHECK(MarkAt(inside, {self, own, person, wall}) == 5.0);
    CHECK(MarkAt(beside, {self, door, {2, 2.4, {"NPCCollision", "Bullet logic"}}, wall}) == 2.0);
    CHECK(!MarkAt(inside, {self, own}));
    CHECK(MarkAt(onFoot, {self, car, wall}) == 15.0);
    // Another car a metre in front of the player's own, one that the aim meets where it passes over the player's, and one that
    // stands so close that it is in the room of the player's.
    CHECK(MarkAt(inside, {self, {0, 2.6, {"Vehicle", "Bullet logic"}}, {4.2, 8, {"Vehicle", "Bullet logic"}}, wall}) == 4.2);
    CHECK(MarkAt(over, {self, {2.5, 6, {"Vehicle", "Bullet logic"}}, wall}) == 2.5);
    CHECK(std::fabs(*MarkAt(inside, {self, own, {3.2, 8, {"Vehicle", "Bullet logic"}}, wall}) - 4) < 0.1);
    // The chase camera is behind the player and the vehicle, and the aim goes through them. A pickup's bed and its cab have a
    // gap between them, and neither is met.
    CHECK(MarkAt(behind, {{4.5, 6.4, {"Player", "Bullet logic"}}, {4, 8, {"Vehicle", "Bullet logic"}}, {11, 11.4, {"NPCCollision", "Bullet logic"}}, wall}) == 11.0);
    CHECK(MarkAt(behind, {{3, 3.2, {"Vehicle", "Bullet logic"}}, {5.5, 7, {"Vehicle", "Bullet logic"}}, {5.8, 6.2, {"Player", "Bullet logic"}}, wall}) == 20.0);
    CHECK(MarkAt(game::Along{2.5, std::nullopt}, {{0.6, 2.7, {"Player", "Bullet logic"}}, {13, 14, {"Terrain", "Bullet logic"}}}) == 13.0);
}

void TheRoomOfTheirOwnVehicle() {
    // It faces along X, and its middle is under the eye.
    game::Vehicle car{{10, 20, 5}, {0, -1, 0}, {1, 0, 0}, {0, 0, 1}, false}, bike = car;
    bike.bike = true;
    const float eye[3] = {10, 20, 6.2f}, ahead[3] = {110, 20, 6.2f}, aside[3] = {10, 120, 6.2f}, behind[3] = {2, 20, 7}, over[3] = {110, 20, 12}, down[3] = {10, 20, -90};
    const auto leaves = [](const float* from, const float* to, const game::Vehicle& own) { return game::AlongOwn(from, to, own).leaves.value_or(-1); };
    CHECK(std::fabs(leaves(eye, ahead, car) - 4) < 1e-4 && std::fabs(leaves(eye, ahead, bike) - 1.5) < 1e-4);
    // A car whose side is 1.2 m from someone on a bike, or 1.4 m from someone in a car, is not theirs.
    CHECK(std::fabs(leaves(eye, aside, bike) - 0.6) < 1e-4 && std::fabs(leaves(eye, aside, car) - 1.3) < 1e-4);
    CHECK(std::fabs(leaves(eye, down, car) - 1.7) < 1e-4);
    // From behind, through it and over it.
    CHECK(std::fabs(leaves(behind, ahead, car) - 12) < 0.1 && std::fabs(game::AlongOwn(behind, ahead, car).middle - 8) < 0.1);
    CHECK(leaves(behind, over, bike) == -1 && std::fabs(game::AlongOwn(behind, over, bike).middle - 8) < 0.2);
    // Turned a quarter, the side is where the end was.
    game::Vehicle turned{{10, 20, 5}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, false};
    CHECK(std::fabs(leaves(eye, ahead, turned) - 1.3) < 1e-4);
    // Away from it there is nothing of it on the way.
    const float beside[3] = {10, 30, 6}, on[3] = {110, 30, 6};
    CHECK(leaves(beside, on, car) == -1);
}

void TheEyesAreRaisedWhileTheCharacterStands() {
    CHECK(profile::Parse(kGame, "test.toml").eyeRaiseM == 0);
    const profile::Profile p = profile::Parse(kGame + "[vr]\neye_raise_m = 0.1\neye_raise_unless = [\"player_bb.A.B\"]\n", "test.toml");
    CHECK(p.eyeRaiseM == 0.1 && p.eyeRaiseUnless.size() == 1);
    CHECK(ThrowsWith(kGame + "[vr]\neye_raise_m = 1\n", "eye_raise_m") && ThrowsWith(kGame + "[vr]\neye_raise_m = -0.1\n", "eye_raise_m"));
    CHECK(ThrowsWith(kGame + "[vr]\neye_raise_unless = [\"player_bb.A.B\"]\n", "eye_raise_m"));

    for (const double fps : {30.0, 90.0})
        for (const double players : {0.0, 30.0}) {
            headset::Raised raised;
            double now = 0, last = 0;
            // For a second, and how fast at most. It never turns round on the way.
            const auto goes = [&](bool stands, bool aims) {
                double fastest = 0, way = 0;
                for (int i = 0; i < fps; ++i, now += 1 / fps) {
                    const double up = raised.Next(14, stands, players, aims, now), by = up - last;
                    CHECK(by * way >= -1e-9);
                    if (std::fabs(by) > 1e-9) way = by;
                    fastest = std::max(fastest, std::fabs(by) * fps);
                    last = up;
                }
                return fastest;
            };
            // The first frame, after a load or a menu, is where it belongs.
            last = raised.Next(14, true, players, false, now);
            CHECK(last == 14 + players);
            CHECK(goes(true, false) == 0);
            // A crouch takes the game's part alone, and the sights take both.
            CHECK(goes(false, false) <= 40 + 1e-6 && std::fabs(last - players) < 1e-9);
            CHECK(goes(true, false) <= 40 + 1e-6 && std::fabs(last - 14 - players) < 1e-9);
            CHECK(goes(true, true) <= 130 + 1e-6 && last == 0);
            CHECK(goes(true, false) <= 130 + 1e-6 && std::fabs(last - 14 - players) < 1e-9);
        }
    // Someone who has set nothing, in a game that needs nothing.
    headset::Raised none;
    CHECK(none.Next(0, true, 0, false, 0) == 0 && none.Next(0, true, 0, true, 1) == 0);
    // Moving the setting is felt at once, as without the rest.
    headset::Raised set;
    CHECK(set.Next(0, false, 0, false, 0) == 0 && set.Next(0, false, 25, false, 0.01) == 25);
}

void ThePosesThatAreNotStanding() {
    const auto poses = [](std::vector<std::string> texts) {
        std::vector<path::Path> all;
        for (const std::string& t : texts) all.push_back(path::Parse(t));
        return all;
    };
    const auto valueOf = [](const std::string& of, const std::string& name) -> std::int64_t {
        if (of == "Moves" && name == "Crouch") return 1;
        if (of == "Moves" && name == "Slide") return 3;
        throw std::runtime_error("enum " + of + " has no member " + name);
    };
    const game::Poses known(poses({"player_bb.S.Move == Moves.Crouch", "player_bb.S.Swims", "player_bb.S.Move == Moves.Slide"}), valueOf);
    // What the player's state says, and how often it is asked.
    std::optional<double> move = 0, swims = 0;
    int reads = 0;
    const auto read = [&](const path::Path& p) {
        ++reads;
        return p.b == "Move" ? move : swims;
    };
    CHECK(known.Stands(false, read) && reads == 2);
    CHECK(!known.Stands(true, read));
    for (const double pose : {1.0, 3.0}) {
        move = pose;
        CHECK(!known.Stands(false, read));
    }
    move = 5;
    CHECK(known.Stands(false, read));
    swims = 2;
    CHECK(!known.Stands(false, read));
    // Unreadable, as while there is no player.
    swims = std::nullopt;
    CHECK(!known.Stands(false, read));
    // A game that has lost one of them says so where they are looked up, not in every frame.
    bool threw = false;
    try {
        game::Poses lost(poses({"player_bb.S.Move == Moves.Crawl"}), valueOf);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    // Nor does it stop the run: the eyes are the game's from then on.
    game::PosesOfRun run;
    move = swims = 0;
    CHECK(!run.Asked() && !run.Stands(false, read));
    run.Know(poses({"player_bb.S.Move == Moves.Crawl"}), valueOf);
    CHECK(run.Asked() && !run.Stands(false, read));
    game::PosesOfRun broken;
    broken.Know(poses({"player_bb.S.Move == Moves.Crouch"}), valueOf);
    CHECK(broken.Stands(false, read));
    CHECK(!broken.Stands(false, [](const path::Path&) -> std::optional<double> { throw std::runtime_error("no such field"); }));
    CHECK(!broken.Stands(false, read));
}

void TheMarkOutlastsAHull() {
    game::MarkDistance mark;
    CHECK(mark.Next(12.0, 100, 1) == 12);
    // Getting in or out.
    CHECK(mark.Next(0.0, 100, 1.1) == 12 && mark.Next(0.02, 100, 2.9) == 12);
    CHECK(mark.Next(0.4, 100, 3) == 0.4 && mark.Next(std::nullopt, 100, 60) == 100 && mark.Next(0.0, 100, 60.1) == 100);
    // Getting in takes no longer than this, so it is something else that is so close.
    CHECK(mark.Next(0.0, 100, 61.9) == 100 && mark.Next(0.0, 100, 62.1) == 0.1);
    game::MarkDistance fresh;
    CHECK(fresh.Next(0.0, 100, 1) > 0);

    const auto line = [](bool body, bool bullets) {
        return game::KnowsBullets([=](const game::MarkStop& stop) { return stop.preset ? bullets : body; });
    };
    CHECK(line(true, true) == true && line(true, false) == false && !line(false, false) && !line(false, true));
}

void TheShippedProfileLoadsForTheGame() {
    const profile::Profile p = profile::Load(Wide(UHT_RED_PROFILES), L"CYBERPUNK2077.EXE");
    CHECK(p.name == "Cyberpunk 2077" && p.anticheat && p.anticheat->empty());
    CHECK(p.gates.size() == 4 && p.ads && p.ads->aiming.size() == 1);
    CHECK(p.collision.radiusCm == 10.0);
    // The game's camera is under V's chin, so a player in a headset looked out from the neck.
    CHECK(p.eyeRaiseM == 0.14 && p.eyeRaiseUnless.size() == 16);
    // Seated in a car's first person the eye is inside the car's hull: a
    // Vehicle cast there stops every lean at 0 m, so the seated groups must
    // leave Vehicle out and bound the cabin with PhotoModeCamera, while on foot
    // (and in the chase camera) cars still block the lean.
    const auto has = [](const std::vector<std::string>& v, const char* n) { return std::find(v.begin(), v.end(), n) != v.end(); };
    const std::vector<std::string>& onFoot = profile::LeanGroupsFor(p.lean, false);
    const std::vector<std::string>& seated = profile::LeanGroupsFor(p.lean, true);
    CHECK(has(onFoot, "Vehicle") && has(onFoot, "Static") && !has(onFoot, "PhotoModeCamera"));
    CHECK(!has(seated, "Vehicle") && has(seated, "PhotoModeCamera") && has(seated, "Static") && has(seated, "Terrain"));
    CHECK(p.lean.seatedWhen.size() == 1 && p.lean.seatedWhen[0].b == "MountedToVehicle");
    CHECK(p.lean.seatedUnless.size() == 1 && p.lean.seatedUnless[0].b == "IsVehicleInTPP");
    CHECK(profile::Load(Wide(UHT_RED_PROFILES), L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

}  // namespace

void Run() {
    UnknownKeysAndBadPathsAreRefused();
    TheMarkLiesOnWhatAShotStopsOn();
    TheRoomOfTheirOwnVehicle();
    TheEyesAreRaisedWhileTheCharacterStands();
    ThePosesThatAreNotStanding();
    TheMarkOutlastsAHull();
    TheShippedProfileLoadsForTheGame();
}

}  // namespace uht::red::profile_tests
