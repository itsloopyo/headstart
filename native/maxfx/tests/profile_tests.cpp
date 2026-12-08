// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>

#include "check.h"
#include "profile.h"

namespace profile = uht::maxfx::profile;
using Kind = profile::Path::Kind;

namespace {

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"maxfx\"\n";

void PathsAreWhatTheBackendReads() {
    CHECK(profile::ParsePath("camera.zoomed").kind == Kind::CameraZoomed);
    const profile::Path e = profile::ParsePath("export:X_Thing.dll!?isOn@X_Thing@@SI_NXZ");
    CHECK(e.kind == Kind::Export && e.module == L"X_Thing.dll" && e.symbol == "?isOn@X_Thing@@SI_NXZ");
    CHECK(uht::test::Throws([] { profile::ParsePath("export:X_Thing.dll!?getThing@X_Thing@@QAEPAV1@XZ"); }));
    CHECK(uht::test::Throws([] { profile::ParsePath("export:!?isOn@X_Thing@@SI_NXZ"); }));
    CHECK(uht::test::Throws([] { profile::ParsePath("player.dead"); }));
}

void ClassesAreReadOnlyByClassGates() {
    const profile::Profile p = profile::Parse(kGame + "[[gate]]\nkind = \"class\"\npath = \"camera\"\nrequire = [\"A\"]\n", "test.toml");
    CHECK(p.gates.size() == 1 && p.gates[0].path.kind == Kind::Camera && p.gates[0].require.at(0) == "A");
    CHECK(profile::Parse(kGame + "[[gate]]\nkind = \"class\"\npath = \"focus\"\nforbid = [\"M\"]\n", "test.toml").gates[0].path.kind == Kind::Focus);
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"class\"\npath = \"camera.zoomed\"\nforbid = [\"A\"]\n", "a class gate reads camera or focus"));
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"class\"\npath = \"pawn\"\nforbid = [\"A\"]\n", "is not camera or focus"));
    CHECK(ThrowsWith(kGame + "[ads]\naiming = \"camera.zoomed\"\n[[gate]]\nkind = \"while_true\"\npath = \"camera.zoomed\"\nunless = [\"camera\"]\n",
                     "camera.zoomed or export"));
}

void WhatTheBackendHasNotIsRefused() {
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"camera.zoomed\"\n", "no [[follow]]"));
    CHECK(ThrowsWith(kGame + "[zoom]\nbase = \"camera.zoomed\"\n", "no [zoom] base"));
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith(kGame + "[absent]\nhead = \" \"\n", "must say what the game does not have"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "maxfx"));
}

void CollisionIsOnByDefaultAndReadFromItsTable() {
    const profile::Profile plain = profile::Parse(kGame, "test.toml");
    CHECK(plain.collision.enabled && plain.collision.radiusCm == 15.0);
    const profile::Profile set = profile::Parse(kGame + "[collision]\nenabled = false\nradius_cm = 20\n", "test.toml");
    CHECK(!set.collision.enabled && set.collision.radiusCm == 20.0);
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 20\n", "radius"));
}

void TheLevelCameraAndWideningAreReadFromTheirTables() {
    const profile::Profile plain = profile::Parse(kGame, "test.toml");
    CHECK(plain.levelCameraHeldBy == "X_LevelRuntimeCamera" && !plain.widescreen);
    const profile::Profile set = profile::Parse(kGame + "[level_camera]\nheld_by = \"X_GameMode\"\n[widescreen]\nenabled = true\n", "test.toml");
    CHECK(set.levelCameraHeldBy == "X_GameMode" && set.widescreen);
    CHECK(ThrowsWith(kGame + "[level_camera]\nheld_by = \" \"\n", "needs held_by"));
    CHECK(ThrowsWith(kGame + "[level_camera]\nclass = \"X\"\n", "needs held_by"));
    CHECK(ThrowsWith(kGame + "[widescreen]\n", "needs enabled"));
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "profile_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("PathsAreWhatTheBackendReads", [] { PathsAreWhatTheBackendReads(); });
    uht::test::Run("ClassesAreReadOnlyByClassGates", [] { ClassesAreReadOnlyByClassGates(); });
    uht::test::Run("WhatTheBackendHasNotIsRefused", [] { WhatTheBackendHasNotIsRefused(); });
    uht::test::Run("CollisionIsOnByDefaultAndReadFromItsTable", [] { CollisionIsOnByDefaultAndReadFromItsTable(); });
    uht::test::Run("TheLevelCameraAndWideningAreReadFromTheirTables", [] { TheLevelCameraAndWideningAreReadFromTheirTables(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
