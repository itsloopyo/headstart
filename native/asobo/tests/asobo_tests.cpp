// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <string>

#include "asobo_math.h"
#include "check.h"
#include "classes.h"
#include "discover.h"
#include <cameraunlock/memory/msvc_rtti.h>
#include <cameraunlock/memory/exe_mapper.h>
#include "player.h"
#include "profile.h"
#include "reticle.h"

using namespace uht::asobo;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

const char* const kGame = "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\nengine = \"asobo\"\nanticheat = []\n";

void FirstPersonReadsTheHeadBonesKeyAndTheEye() {
    const std::string game = kGame;
    const profile::Profile p = profile::Parse(
        game + "[first_person]\nhead_bone = \"65D5EBE568BB61AB\"\neye_offset_m = [0.0, 0.07, 0.12]\nnear_clip_m = 0.08\n[hotkeys]\nfirst_person = \"Home\"\n",
        "g.toml");
    CHECK(p.firstPerson.has_value());
    CHECK(p.firstPerson->headBone == 0x65D5EBE568BB61ABull);
    CHECK(Near(p.firstPerson->eyeOffsetM[1], 0.07) && Near(p.firstPerson->eyeOffsetM[2], 0.12));
    CHECK(Near(p.firstPerson->nearClipM, 0.08));
    CHECK(p.firstPerson->key == "Home");
}

void AProfileWithTheGameAloneIsRead() {
    const profile::Profile p = profile::Parse(kGame, "g.toml");
    CHECK(p.name == "G" && p.anticheat && p.anticheat->empty());
}

bool Refused(const std::string& text, const std::string& because = {}) {
    try {
        profile::Parse(text, "g.toml");
    } catch (const std::exception& e) {
        return std::string(e.what()).find(because) != std::string::npos;
    }
    return false;
}

// The backend has no lean collision or path reads, so a profile that asks for
// them is refused rather than read and ignored; first person needs the head
// bone's key, since the game names bones by key alone.
void WhatTheBackendDoesNotDoIsRefused() {
    const std::string game = kGame;
    CHECK(Refused(game + "[first_person]\nnear_clip_m = 0.05\n"));
    CHECK(Refused(game + "[first_person]\nhead_bone = \"65D5EBE568BB61ABX\"\n"));
    CHECK(Refused(game + "[first_person]\nhead_bone = \"\"\n"));
    CHECK(Refused(game + "[hotkeys]\nfirst_person = \"Home\"\n"));
    CHECK(Refused(game + "[collision]\nenabled = true\n"));
    CHECK(Refused(game + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "is a path into the game"));
    CHECK(Refused(game + "[ads]\naiming = \"a.b\"\n", "is a path into the game"));
}

// A camera the look-at builder makes looking along the world's +Z, with world up +Y: its
// right row is forward x up = -X.
void ACameraLookingDownZIsLevelAndUnturned() {
    const float m[16] = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1};
    const auto v = ReadView(m);
    CHECK(v.has_value());
    Vec3 eye;
    Rot rot;
    ToShared(*v, eye, rot);
    CHECK(Near(rot.yaw, 0) && Near(rot.pitch, 0) && Near(rot.roll, 0));
    CHECK(Near(eye.x, 400) && Near(eye.y, -200) && Near(eye.z, 300));
}

void AViewGoesToTheSharedFrameAndBackUnchanged() {
    const Rot in{12.0, -40.0, 7.0};
    const Vec3 at{150.0, -20.0, 80.0};
    const View v = FromShared(at, in);
    float m[16];
    WriteView(v, m);
    const auto back = ReadView(m);
    CHECK(back.has_value());
    Vec3 eye;
    Rot rot;
    ToShared(*back, eye, rot);
    CHECK(Near(rot.pitch, in.pitch, 1e-3) && Near(rot.yaw, in.yaw, 1e-3) && Near(rot.roll, in.roll, 1e-3));
    CHECK(Near(eye.x, at.x, 1e-3) && Near(eye.y, at.y, 1e-3) && Near(eye.z, at.z, 1e-3));
}

void AMatrixThatIsNoCameraIsRefused() {
    const float scaled[16] = {-2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    CHECK(!ReadView(scaled).has_value());
    const float skew[16] = {-1, 0, 0, 0, 0.7071f, 0.7071f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    CHECK(!ReadView(skew).has_value());
}

void TheMovedCharacterIsTheOneNotInactive() {
    std::string why;
    CHECK(player::Moved({"CS_Class_INACTIVE", "CS_Class_RUN", "CS_Class_INACTIVE"}, why) == "CS_Class_RUN");
    CHECK(player::Moved({"CS_Class_INACTIVE", "CS_Class_INACTIVE"}, why) == player::kInactive);
    why.clear();
    CHECK(player::Moved({"CS_Class_RUN", "CS_Class_WALK"}, why).empty() && why.find("2 characters") != std::string::npos);
    why.clear();
    CHECK(player::Moved({"CS_Class_RUN", ""}, why).empty() && why.find("gone") != std::string::npos);
    why.clear();
    CHECK(player::Moved({}, why).empty() && !why.empty());
}

void ThePoseIsHeldInDeathACutsceneWaitAndWithNoneMoved() {
    CHECK(!player::HeldFor("CS_Class_INACTIVE", "").empty());
    CHECK(!player::HeldFor("CS_Class_WAITRTC", "").empty());
    for (const std::string& s : player::kDeath) CHECK(!player::HeldFor(s, "").empty());
    CHECK(player::HeldFor("CS_Class_RUN", "").empty());
    // With no character read, a death or a cutscene could not be told from play.
    CHECK(player::HeldFor("", "2 characters are moved at once").find("2 characters are moved at once") != std::string::npos);
}

void AClassNameLosesItsDecoration() {
    CHECK(classes::Plain(".?AVCS_Class_RUN@@") == "CS_Class_RUN");
    CHECK(classes::Plain("CS_Class_RUN") == "CS_Class_RUN");
    CHECK(classes::Plain(".?AV@@") == "");
    CHECK(classes::Plain("@@") == "@@");
}

// The backend draws GameFov, so a profile may keep the game's own FOV.
void AProfileMayKeepTheGamesFov() {
    const profile::Profile p = profile::Parse(std::string(kGame) + "[view]\nkeep_game_fov = \"every shot is framed\"\n", "g.toml");
    CHECK(p.keepGameFov == "every shot is framed");
}

// The clean aim on a drawn view turned by the head: centred unturned, on the
// side the head turned away from, and on the edge once behind.
void TheAimIsPlacedWhereTheCleanAimShows() {
    const double fwd[3] = {0, 0, 1}, right[3] = {1, 0, 0}, up[3] = {0, 1, 0};
    const double tanX = 1.0, tanY = 0.5;
    const reticle::Offset centred = reticle::AimOffset(fwd, right, up, fwd, tanX, tanY);
    CHECK(Near(centred.dx, 0) && Near(centred.dy, 0));
    // The head turned 20 degrees right: the aim straight ahead shows left of centre.
    const double a = 20.0 * kDeg;
    const double turnedFwd[3] = {std::sin(a), 0, std::cos(a)}, turnedRight[3] = {std::cos(a), 0, -std::sin(a)};
    const reticle::Offset left = reticle::AimOffset(fwd, turnedRight, up, turnedFwd, tanX, tanY);
    CHECK(Near(left.dx, -std::tan(a) / 2, 1e-9) && Near(left.dy, 0));
    // The head pitched up 10 degrees: the aim shows below centre, y down.
    const double p = 10.0 * kDeg;
    const double pitchedFwd[3] = {0, std::sin(p), std::cos(p)}, pitchedUp[3] = {0, std::cos(p), -std::sin(p)};
    const reticle::Offset below = reticle::AimOffset(fwd, right, pitchedUp, pitchedFwd, tanX, tanY);
    CHECK(Near(below.dx, 0) && Near(below.dy, std::tan(p) / tanY / 2, 1e-9));
    // Turned 120 degrees right: the aim is behind, on the left edge.
    const double b = 120.0 * kDeg;
    const double behindFwd[3] = {std::sin(b), 0, std::cos(b)}, behindRight[3] = {std::cos(b), 0, -std::sin(b)};
    const reticle::Offset edge = reticle::AimOffset(fwd, behindRight, up, behindFwd, tanX, tanY);
    CHECK(Near(edge.dx, -0.5) && Near(edge.dy, 0));
}

// Discovery over an installed APlagueTaleInnocence_x64.exe, against what it
// found in the build it was written for. The bone's parent and the skin
// matrices in an element were fixed numbers in the backend before they were
// read from the game's code.
void InstalledGame(const std::string& path) {
    const cameraunlock::memory::MappedExe m = cameraunlock::memory::MapExe(path, cameraunlock::memory::PointersAt::HeaderImageBase);
    if (!m.Is64()) throw std::runtime_error("not a 64-bit PE file");
    const cameraunlock::memory::pe::Image image(m.At(), m.PreferredBase());
    const cameraunlock::memory::pe::Rtti rtti(image);
    const found::Found f = found::Discover(image, rtti);
    CHECK(f.skeleton.has_value() && f.palette.has_value());
    if (!f.skeleton || !f.palette) {
        std::printf("  bones: %s; skin matrices: %s\n", f.skeletonMissing.c_str(), f.paletteMissing.c_str());
        return;
    }
    std::printf("%s (TimeDateStamp 0x%08X): bone parent +0x%X, skin matrices current +0x%X, previous +0x%X\n", path.c_str(), m.TimeDateStamp(),
                f.skeleton->boneParent, f.palette->current, f.palette->previous);
    if (m.TimeDateStamp() != 0x5DB84F20) {
        std::printf("  no values are recorded for this build, so only that discovery succeeds is checked\n");
        return;
    }
    // Steam app 752590, build 4336652.
    CHECK(f.skeleton->boneParent == 0xD8);
    CHECK(f.skeleton->handleSerial == 0xC && f.skeleton->objectSerial == 8 && f.skeleton->objectSkeleton == 0x10);
    CHECK(f.palette->bufferCount == 3);
    CHECK(f.palette->current == 0 && f.palette->previous == 0x60);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "asobo_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("AProfileMayKeepTheGamesFov", [] { AProfileMayKeepTheGamesFov(); });
    uht::test::Run("TheAimIsPlacedWhereTheCleanAimShows", [] { TheAimIsPlacedWhereTheCleanAimShows(); });
    uht::test::Run("AProfileWithTheGameAloneIsRead", [] { AProfileWithTheGameAloneIsRead(); });
    uht::test::Run("WhatTheBackendDoesNotDoIsRefused", [] { WhatTheBackendDoesNotDoIsRefused(); });
    uht::test::Run("FirstPersonReadsTheHeadBonesKeyAndTheEye", [] { FirstPersonReadsTheHeadBonesKeyAndTheEye(); });
    uht::test::Run("ACameraLookingDownZIsLevelAndUnturned", [] { ACameraLookingDownZIsLevelAndUnturned(); });
    uht::test::Run("AViewGoesToTheSharedFrameAndBackUnchanged", [] { AViewGoesToTheSharedFrameAndBackUnchanged(); });
    uht::test::Run("AMatrixThatIsNoCameraIsRefused", [] { AMatrixThatIsNoCameraIsRefused(); });
    uht::test::Run("TheMovedCharacterIsTheOneNotInactive", [] { TheMovedCharacterIsTheOneNotInactive(); });
    uht::test::Run("ThePoseIsHeldInDeathACutsceneWaitAndWithNoneMoved", [] { ThePoseIsHeldInDeathACutsceneWaitAndWithNoneMoved(); });
    uht::test::Run("AClassNameLosesItsDecoration", [] { AClassNameLosesItsDecoration(); });
    const char* exes = std::getenv("ASOBO_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in ASOBO_GAME_EXES: the installed-game check did not run.\n");
    } else {
        const std::string list = exes;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    ++uht::test::g_failures;
                    std::printf("FAIL InstalledGame %s threw: %s\n", one.c_str(), e.what());
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
