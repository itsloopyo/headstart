// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::stormworks::profile;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"stormworks\"\n";

void PathsAndOtherEnginesAreRefused() {
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "is a path into the game"));
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith(kGame + "[collision]\nradius_cm = 12\n", "collision"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the stormworks backend"));
}

void GameFovMayBeKeptForAGame() {
    CHECK(profile::Parse(kGame, "test.toml").keepGameFov.empty());
    CHECK(profile::Parse(kGame + "[view]\nkeep_game_fov = \"shot by shot\"\n", "test.toml").keepGameFov == "shot by shot");
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "profile_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("PathsAndOtherEnginesAreRefused", [] { PathsAndOtherEnginesAreRefused(); });
    uht::test::Run("GameFovMayBeKeptForAGame", [] { GameFovMayBeKeptForAGame(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
