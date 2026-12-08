// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::dawn::profile;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"dawn\"\n";

void TheLeansStandoffIsRead() {
    const profile::Profile p = profile::Parse(kGame + "[collision]\nradius_cm = 12\n", "test.toml");
    CHECK(p.collision.enabled && p.collision.radiusCm == 12);
    CHECK(!profile::Parse(kGame + "[collision]\nenabled = false\n", "test.toml").collision.enabled);
    CHECK(ThrowsWith(kGame + "[collision]\nradius_cm = 0\n", "radius_cm must be above 0"));
    CHECK(ThrowsWith(kGame + "[collision]\nlayers = 3\n", "has no key 'layers'"));
}

void AbsentNamesOnlyWhatTheBackendReports() {
    const profile::Profile p = profile::Parse(kGame + "[absent]\nhead = \"no body\"\nlight-follow = \"no lamp\"\n", "test.toml");
    CHECK(p.absent.at("head") == "no body" && p.absent.at("light-follow") == "no lamp");
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith(kGame + "[absent]\nhead = \" \"\n", "must say what the game does not have"));
}

void PathsAndOtherEnginesAreRefused() {
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the dawn backend"));
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "profile_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("TheLeansStandoffIsRead", [] { TheLeansStandoffIsRead(); });
    uht::test::Run("AbsentNamesOnlyWhatTheBackendReports", [] { AbsentNamesOnlyWhatTheBackendReports(); });
    uht::test::Run("PathsAndOtherEnginesAreRefused", [] { PathsAndOtherEnginesAreRefused(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
