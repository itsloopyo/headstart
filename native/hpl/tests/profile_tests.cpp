// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::hpl::profile;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"hpl\"\n";

void AGateReadsAScriptFunctionByName() {
    const profile::Profile p =
        profile::Parse(kGame + "[[gate]]\nkind = \"while_below\"\npath = \"GetPlayerHealth\"\nvalue = 0.5\nreason = \"dead\"\n", "test.toml");
    CHECK(p.gates.size() == 1 && p.gates[0].path.function == "GetPlayerHealth" && p.gates[0].value == 0.5);
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"player.IsDead\"\n", "is not the name of a script function or a held model"));
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"class\"\npath = \"Player\"\n", "names a root alone"));
}

void TheLeansStandoffIsTheProfiles() {
    CHECK(profile::Parse(kGame, "test.toml").collision.enabled);
    CHECK(profile::Parse(kGame + "[collision]\nradius_cm = 12\n", "test.toml").collision.radiusCm == 12);
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 8\n", "no key 'radius'"));
}

void AbsentNamesOnlyWhatTheBackendReports() {
    const profile::Profile p = profile::Parse(kGame + "[absent]\nhead = \"no body\"\nlight-follow = \"no beam\"\n", "test.toml");
    CHECK(p.absent.at("head") == "no body" && p.absent.at("light-follow") == "no beam");
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith(kGame + "[absent]\nhead = \" \"\n", "must say what the game does not have"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"hpl3\"\n", "this is the hpl backend"));
}

void AFollowNamesAHeldModel() {
    const profile::Profile p = profile::Parse(kGame + "[[follow]]\ncomponent = \"Flashlight\"\n[[follow]]\ncomponent = \"Glowstick\"\n", "test.toml");
    CHECK(p.follows.size() == 2 && p.follows[0].component.text == "Flashlight" && p.follows[1].component.text == "Glowstick");
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"hud.Flashlight\"\n", "is not the name of a script function or a held model"));
    CHECK(ThrowsWith(kGame + "[[follow]]\nmultiplier = 1.5\n", "[[follow]] needs a component path"));
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"lantern\"\n[absent]\nlight-follow = \"no beam\"\n", "[absent] light-follow and a [[follow]] together"));
}

void HeldCarriedNamesModelsThatDoNotTurn() {
    const profile::Profile p =
        profile::Parse(kGame + "[held]\ncarried = [\"lantern\"]\n[absent]\nlight-follow = \"point lights only\"\n", "test.toml");
    CHECK(p.carried.size() == 1 && p.carried[0] == "lantern" && p.follows.empty());
    CHECK(profile::Parse(kGame, "test.toml").carried.empty());
    CHECK(ThrowsWith(kGame + "[held]\ncarried = [\"hands.lantern\"]\n", "is not the name of a script function or a held model"));
    CHECK(ThrowsWith(kGame + "[held]\ncarried = []\n", "[held] carried names no held model"));
    CHECK(ThrowsWith(kGame + "[held]\ncarried = [\"lantern\", \"lantern\"]\n", "names lantern twice"));
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"lantern\"\n[held]\ncarried = [\"lantern\"]\n", "both name lantern"));
    CHECK(ThrowsWith(kGame + "[held]\ncarried = [\"lantern\"]\nturned = [\"lantern\"]\n", "no key 'turned'"));
}

void TheShippedProfilesLoadForTheirGames() {
    const std::wstring dir = L"" UHT_HPL_PROFILES;
    const profile::Profile amnesia = profile::Load(dir, L"Amnesia.exe");
    CHECK(amnesia.name == "Amnesia: The Dark Descent" && amnesia.collision.enabled && amnesia.absent.count("head") &&
          amnesia.absent.count("light-follow") && amnesia.follows.empty() && amnesia.carried.size() == 1 && amnesia.carried[0] == "lantern" &&
          amnesia.gates.size() == 1);
    CHECK(profile::Load(dir, L"Amnesia_NoSteam.exe").name == "Amnesia: The Dark Descent");
    CHECK(profile::Load(dir, L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "profile_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("AGateReadsAScriptFunctionByName", [] { AGateReadsAScriptFunctionByName(); });
    uht::test::Run("TheLeansStandoffIsTheProfiles", [] { TheLeansStandoffIsTheProfiles(); });
    uht::test::Run("AbsentNamesOnlyWhatTheBackendReports", [] { AbsentNamesOnlyWhatTheBackendReports(); });
    uht::test::Run("AFollowNamesAHeldModel", [] { AFollowNamesAHeldModel(); });
    uht::test::Run("HeldCarriedNamesModelsThatDoNotTurn", [] { HeldCarriedNamesModelsThatDoNotTurn(); });
    uht::test::Run("TheShippedProfilesLoadForTheirGames", [] { TheShippedProfilesLoadForTheirGames(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
