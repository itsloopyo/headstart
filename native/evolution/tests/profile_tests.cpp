// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::evolution::profile;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"evolution\"\n";

void CollisionIsRefusedWithoutAWorldQuery() {
    CHECK(ThrowsWith(kGame + "[collision]\nradius_cm = 12\n", "the Evolution backend has none"));
}

void AbsentNamesOnlyWhatTheBackendReports() {
    const profile::Profile p = profile::Parse(kGame + "[absent]\nhead = \"no body\"\nlight-follow = \"no lamp\"\n", "test.toml");
    CHECK(p.absent.at("head") == "no body" && p.absent.at("light-follow") == "no lamp");
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith(kGame + "[absent]\nhead = \" \"\n", "must say what the game does not have"));
    CHECK(ThrowsWith(kGame + "[absent]\nads = \"no sights\"\n", "reads the sights from the player's avatar itself"));
}

void PathsAndOtherEnginesAreRefused() {
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the evolution backend"));
}

void AGameNoProfileNamesIsRefused() {
    try {
        profile::Load(L"no such folder", L"DarknessII.exe");
        CHECK(!"Load threw");
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("no profile in no such folder names DarknessII.exe") != std::string::npos);
    }
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "profile_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("CollisionIsRefusedWithoutAWorldQuery", [] { CollisionIsRefusedWithoutAWorldQuery(); });
    uht::test::Run("AbsentNamesOnlyWhatTheBackendReports", [] { AbsentNamesOnlyWhatTheBackendReports(); });
    uht::test::Run("PathsAndOtherEnginesAreRefused", [] { PathsAndOtherEnginesAreRefused(); });
    uht::test::Run("AGameNoProfileNamesIsRefused", [] { AGameNoProfileNamesIsRefused(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
