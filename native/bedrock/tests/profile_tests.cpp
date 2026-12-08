// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstdio>
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

#include "profile.h"
#include "session_reason.h"

namespace profile = uht::bedrock::profile;
using uht::bedrock::session::AfterPvpRule;
using uht::bedrock::session::Reason;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
    ++g_checks;
    std::cout << (condition ? "  ok:   " : "  FAIL: ") << name << "\n";
    if (!condition) ++g_failures;
}

bool Throws(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

std::wstring Wide(const char* s) { return std::wstring(s, s + std::char_traits<char>::length(s)); }

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"bedrock\"\n";

}  // namespace

// A test that throws counts as one failed check, and the run goes on to the next.
void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_checks;
        ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

int main() {
    Run("Parsing", [] {
        const profile::Profile p = profile::Parse(kGame, "test.toml");
        Check(p.gates.menu && p.zoom.enabled && p.reticle.enabled,
              "the menu gate, zoom compensation and the crosshair are on unless a profile turns them off");
        Check(Throws(kGame + "[gates]\nsession = false\n", "no key 'session'"), "no profile turns the session gate off");
        Check(Throws(kGame + "[position]\nbasis = \"horizon\"\n", "[position] would change nothing"),
              "a [position], which this backend cannot honour, is refused rather than ignored");

        Check(Throws(kGame + "[gates]\npvp = false\n", "no key 'pvp'"), "a misspelt gate throws with its name");
        Check(Throws("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the bedrock backend"),
              "a profile for another engine is refused");
        Check(Throws(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"),
              "a follow, which names a path into the game, is refused rather than ignored");
        Check(p.collision.enabled && p.collision.radiusCm == 15.0,
              "the lean is kept 15 cm off blocks unless a profile says otherwise");
        const profile::Profile off = profile::Parse(kGame + "[collision]\nenabled = false\nradius_cm = 8\n", "test.toml");
        Check(!off.collision.enabled && off.collision.radiusCm == 8.0,
              "[collision] turns the block query off and sets its standoff");
        Check(Throws(kGame + "[collision]\nradius_cm = 0\n", "radius_cm must be above 0"), "a standoff of zero is refused");
        Check(Throws(kGame + "[reticle]\ndistance_m = 0\n", "distance_m must be above 0"),
              "a crosshair distance of zero is refused");
    });
    Run("PvpRule", [] {
        const profile::Profile p = profile::Parse(kGame, "test.toml");
        // The session gate's PvP rule, from what the profile records of anti-cheat.
        const bool noneHolds = uht::profile::PvpGatesHold(profile::Parse(kGame + "anticheat = []\n", "test.toml").anticheat);
        const bool keyMissingHolds = uht::profile::PvpGatesHold(p.anticheat);
        const bool vacHolds = uht::profile::PvpGatesHold(profile::Parse(kGame + "anticheat = [\"vac\"]\n", "test.toml").anticheat);
        Check(!noneHolds && keyMissingHolds && vacHolds, "PvP holds unless [game] anticheat = []");
        Check(AfterPvpRule(Reason::PvpCombat, noneHolds) == Reason::Allowed, "with no anti-cheat a fight between players is let through");
        Check(AfterPvpRule(Reason::NotInWorld, noneHolds) == Reason::NotInWorld && AfterPvpRule(Reason::Allowed, noneHolds) == Reason::Allowed,
              "with no anti-cheat, being outside a world still holds and an allow stays one");
        Check(AfterPvpRule(Reason::PvpCombat, keyMissingHolds) == Reason::PvpCombat &&
                  AfterPvpRule(Reason::PvpCombat, vacHolds) == Reason::PvpCombat,
              "without the key, or with anti-cheat named, a fight between players holds");
    });
    Run("ShippedProfiles", [] {
        const profile::Profile mc = profile::Load(Wide(UHT_BEDROCK_PROFILES), L"MINECRAFT.WINDOWS.EXE");
        Check(mc.name == "Minecraft: Bedrock Edition" && mc.reticle.distanceCm == 10000.0,
              "Minecraft's profile loads by its exe, whatever the case, and puts a crosshair that hits nothing 100 m out");
        Check(profile::Load(Wide(UHT_BEDROCK_PROFILES), L"Unknown.exe").source.rfind("engine defaults", 0) == 0,
              "an exe no profile names gets the engine defaults");
    });

    std::cout << "profile: " << g_checks - g_failures << " of " << g_checks << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
