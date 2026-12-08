// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <stdexcept>
#include <vector>
#include <string>

#include "check.h"
#include "profile.h"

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

void TheShippedProfileLoadsForTheGame() {
    const profile::Profile p = profile::Load(Wide(UHT_RED_PROFILES), L"CYBERPUNK2077.EXE");
    CHECK(p.name == "Cyberpunk 2077" && p.anticheat && p.anticheat->empty());
    CHECK(p.gates.size() == 4 && p.ads && p.ads->aiming.size() == 1);
    CHECK(p.collision.radiusCm == 10.0);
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
    TheShippedProfileLoadsForTheGame();
}

}  // namespace uht::red::profile_tests
