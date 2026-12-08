// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::thekla::profile;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"thekla\"\n";

void TheLeansStandoffIsTheProfiles() {
    CHECK(profile::Parse(kGame, "test.toml").collision.enabled);
    CHECK(profile::Parse(kGame + "[collision]\nradius_cm = 12\n", "test.toml").collision.radiusCm == 12);
    CHECK(!profile::Parse(kGame + "[collision]\nenabled = false\n", "test.toml").collision.enabled);
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 8\n", "no key 'radius'"));
}

void AbsentNamesOnlyWhatTheBackendReports() {
    const profile::Profile p = profile::Parse(kGame + "[absent]\nlight-follow = \"no lamp\"\n", "test.toml");
    CHECK(p.absent.at("light-follow") == "no lamp");
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    // The backend moves the head, so a profile cannot say the game has none.
    CHECK(ThrowsWith(kGame + "[absent]\nhead = \"no body\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith(kGame + "[absent]\nlight-follow = \" \"\n", "must say what the game does not have"));
}

void PathsAndOtherEnginesAreRefused() {
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the thekla backend"));
}

void TheShippedProfileLoadsForTheGame() {
    const std::wstring dir = L"" UHT_THEKLA_PROFILES;
    const profile::Profile p = profile::Load(dir, L"witness64_d3d11.exe");
    CHECK(p.name == "The Witness" && p.anticheat && p.anticheat->empty());
    CHECK(p.collision.enabled && p.absent.count("light-follow") && !p.absent.count("head"));
    CHECK(profile::Load(dir, L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

}  // namespace

int main() {
    uht::test::Run("TheLeansStandoffIsTheProfiles", [] { TheLeansStandoffIsTheProfiles(); });
    uht::test::Run("AbsentNamesOnlyWhatTheBackendReports", [] { AbsentNamesOnlyWhatTheBackendReports(); });
    uht::test::Run("PathsAndOtherEnginesAreRefused", [] { PathsAndOtherEnginesAreRefused(); });
    uht::test::Run("TheShippedProfileLoadsForTheGame", [] { TheShippedProfileLoadsForTheGame(); });
    return uht::test::Tally();
}
