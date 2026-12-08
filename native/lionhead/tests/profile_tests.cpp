// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::lionhead::profile;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

std::wstring Wide(const char* s) { return std::wstring(s, s + std::char_traits<char>::length(s)); }

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"lionhead\"\n";

void TheSeaIsLeftOutUnlessTheProfileKeepsIt() {
    CHECK(profile::Parse(kGame, "test.toml").seaOff);
    CHECK(!profile::Parse(kGame + "[sea]\nhide = false\n", "test.toml").seaOff);
    CHECK(ThrowsWith(kGame + "[sea]\nhidden = true\n", "no key 'hidden'"));
}

void TheScreenTakesTheDesktopsSizeUnlessTheProfileSaysNot() {
    CHECK(profile::Parse(kGame, "test.toml").desktopSize);
    CHECK(!profile::Parse(kGame + "[screen]\ndesktop_size = false\n", "test.toml").desktopSize);
    CHECK(ThrowsWith(kGame + "[screen]\nwidth = 5120\n", "no key 'width'"));
}

void UnknownKeysPathsAndEnginesAreRefused() {
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 8\n", "no key 'radius'"));
    // The eye is held off the land by the game camera's own radius, so a radius of the profile's is refused.
    CHECK(ThrowsWith(kGame + "[collision]\nradius_cm = 8\n", "no key 'radius_cm'"));
    CHECK(!profile::Parse(kGame + "[collision]\nenabled = false\n", "test.toml").collision.enabled);
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the lionhead backend"));
}

void TheShippedProfileLoadsForTheGame() {
    const profile::Profile p = profile::Load(Wide(UHT_LIONHEAD_PROFILES), L"RUNBLACK.EXE");
    CHECK(p.name == "Black & White" && p.seaOff && p.desktopSize && p.collision.enabled);
    CHECK(profile::Load(Wide(UHT_LIONHEAD_PROFILES), L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

}  // namespace

int main() {
    uht::test::Run("TheSeaIsLeftOutUnlessTheProfileKeepsIt", [] { TheSeaIsLeftOutUnlessTheProfileKeepsIt(); });
    uht::test::Run("TheScreenTakesTheDesktopsSizeUnlessTheProfileSaysNot", [] { TheScreenTakesTheDesktopsSizeUnlessTheProfileSaysNot(); });
    uht::test::Run("UnknownKeysPathsAndEnginesAreRefused", [] { UnknownKeysPathsAndEnginesAreRefused(); });
    uht::test::Run("TheShippedProfileLoadsForTheGame", [] { TheShippedProfileLoadsForTheGame(); });
    return uht::test::Tally();
}
