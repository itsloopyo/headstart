// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::obscure::profile;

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

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"obscure\"\n";

void CollisionIsOnUnlessTheProfileTurnsItOff() {
    const profile::Profile p = profile::Parse(kGame, "test.toml");
    CHECK(p.collision.enabled && p.collision.radiusCm == 15.0);
    const profile::Profile off = profile::Parse(kGame + "[collision]\nenabled = false\nradius_cm = 8\n", "test.toml");
    CHECK(!off.collision.enabled && off.collision.radiusCm == 8.0);
    CHECK(ThrowsWith(kGame + "[collision]\nradius_cm = 0\n", "radius_cm must be above 0"));
}

void UnknownKeysPathsAndEnginesAreRefused() {
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 8\n", "no key 'radius'"));
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the obscure backend"));
}

void RemasterComesFromTheProfile() {
    const profile::Profile p = profile::Parse(kGame, "test.toml");
    CHECK(p.remaster.widescreen && p.remaster.atmosphere && p.remaster.overrideFiles && p.remaster.fpsLimit == 0 && p.remaster.anisotropy == 16);
    const profile::Profile off = profile::Parse(kGame + "[remaster]\nenabled = false\n", "test.toml");
    CHECK(!off.remaster.widescreen && !off.remaster.atmosphere && !off.remaster.overrideFiles && off.remaster.anisotropy == 0);
    CHECK(ThrowsWith(kGame + "[remaster]\nhaze = true\n", "no key 'haze'"));
}

void TheShippedProfileLoadsForTheGame() {
    const profile::Profile p = profile::Load(Wide(UHT_OBSCURE_PROFILES), L"OBSCURE.EXE");
    CHECK(p.name == "ObsCure" && p.collision.enabled);
    CHECK(profile::Load(Wide(UHT_OBSCURE_PROFILES), L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

}  // namespace

int main() {
    uht::test::Run("CollisionIsOnUnlessTheProfileTurnsItOff", [] { CollisionIsOnUnlessTheProfileTurnsItOff(); });
    uht::test::Run("UnknownKeysPathsAndEnginesAreRefused", [] { UnknownKeysPathsAndEnginesAreRefused(); });
    uht::test::Run("RemasterComesFromTheProfile", [] { RemasterComesFromTheProfile(); });
    uht::test::Run("TheShippedProfileLoadsForTheGame", [] { TheShippedProfileLoadsForTheGame(); });
    return uht::test::Tally();
}
