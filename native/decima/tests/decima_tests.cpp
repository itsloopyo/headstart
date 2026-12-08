// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>

#include "check.h"
#include "decima_math.h"
#include "discover.h"
#include "held.h"
#include <cameraunlock/memory/exe_mapper.h>
#include "profile.h"
#include "rtti.h"

using namespace uht::decima;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

const char* const kGame = "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\nengine = \"decima\"\nanticheat = []\n";

// Refused for the reason `because` names, not by some other throw.
bool Refused(const std::string& text, const std::string& because) {
    try {
        profile::Parse(text, "g.toml");
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(because) != std::string::npos) return true;
        std::printf("    refused, but for another reason: %s\n", e.what());
        return false;
    }
    return false;
}

void AProfileWithTheGameAloneIsRead() {
    const profile::Profile p = profile::Parse(kGame, "g.toml");
    CHECK(p.name == "G" && p.anticheat && p.anticheat->empty());
}

// The backend reads nothing by path, its first person is the game's own subjective
// camera with nothing to set, and it has no lean collision or GameFov, so a profile
// that asks for them is refused rather than read and ignored.
void WhatTheBackendDoesNotDoIsRefused() {
    const std::string game = kGame;
    CHECK(Refused(game + "[first_person]\nnear_clip_m = 0.05\n", "has no key 'first_person'"));
    CHECK(Refused(game + "[collision]\nenabled = true\n", "has no key 'collision'"));
    CHECK(Refused(game + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "the Decima backend reads nothing by name"));
    CHECK(Refused(game + "[ads]\naiming = \"a.b\"\n", "the Decima backend reads nothing by name"));
    CHECK(Refused(game + "[view]\nkeep_game_fov = \"framed\"\n", "never draws GameFov"));
}

Transform Level(double x, double y, double z) {
    // Right +X, forward +Y, up +Z: a camera looking north, level.
    Transform t{};
    t.position[0] = x;
    t.position[1] = y;
    t.position[2] = z;
    const float cols[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::memcpy(t.columns, cols, sizeof cols);
    return t;
}

// A camera looking along the world's +Y with Z up is the shared frame's
// unturned, level view, and its eye comes over in centimetres with X and Y swapped.
void ACameraLookingAlongYIsLevelAndUnturned() {
    const auto v = ReadView(Level(2, 3, 4));
    CHECK(v.has_value());
    Vec3 eye;
    Rot rot;
    ToShared(*v, eye, rot);
    CHECK(Near(rot.yaw, 0) && Near(rot.pitch, 0) && Near(rot.roll, 0));
    CHECK(Near(eye.x, 300) && Near(eye.y, 200) && Near(eye.z, 400));
}

// Turned to look along +X, its right: yaw +90 in the shared frame (positive right).
// Looking up 30 degrees: pitch +30. Rolled so its right dips: roll positive right.
void TheSignsFollowTheSharedFrame() {
    Transform t = Level(0, 0, 0);
    const float right[9] = {0, -1, 0, 1, 0, 0, 0, 0, 1};
    std::memcpy(t.columns, right, sizeof right);
    Vec3 eye;
    Rot rot;
    ToShared(*ReadView(t), eye, rot);
    CHECK(Near(rot.yaw, 90, 1e-4) && Near(rot.pitch, 0, 1e-4));
    const double p = 30 * kDeg;
    const float up[9] = {1, 0, 0, 0, static_cast<float>(std::cos(p)), static_cast<float>(std::sin(p)), 0, static_cast<float>(-std::sin(p)),
                         static_cast<float>(std::cos(p))};
    std::memcpy(t.columns, up, sizeof up);
    ToShared(*ReadView(t), eye, rot);
    CHECK(Near(rot.pitch, 30, 1e-4) && Near(rot.yaw, 0, 1e-4) && Near(rot.roll, 0, 1e-4));
    const double r = 20 * kDeg;
    // Rolled about forward (+Y) so the right column dips below the horizon.
    const float rolled[9] = {static_cast<float>(std::cos(r)), 0, static_cast<float>(-std::sin(r)), 0, 1, 0, static_cast<float>(std::sin(r)), 0,
                             static_cast<float>(std::cos(r))};
    std::memcpy(t.columns, rolled, sizeof rolled);
    ToShared(*ReadView(t), eye, rot);
    CHECK(Near(rot.roll, 20, 1e-4) && Near(rot.yaw, 0, 1e-4) && Near(rot.pitch, 0, 1e-4));
}

void AViewGoesToTheSharedFrameAndBackUnchanged() {
    const Rot in{12.0, -40.0, 7.0};
    const Vec3 at{150.0, -20.0, 80.0};
    Transform t{};
    WriteView(FromShared(at, in), t);
    const auto back = ReadView(t);
    CHECK(back.has_value());
    Vec3 eye;
    Rot rot;
    ToShared(*back, eye, rot);
    CHECK(Near(rot.pitch, in.pitch, 1e-3) && Near(rot.yaw, in.yaw, 1e-3) && Near(rot.roll, in.roll, 1e-3));
    CHECK(Near(eye.x, at.x, 1e-6) && Near(eye.y, at.y, 1e-6) && Near(eye.z, at.z, 1e-6));
}

void ATransformThatIsNoCameraIsRefused() {
    Transform t = Level(0, 0, 0);
    t.columns[0] = 2;
    CHECK(!ReadView(t).has_value());
    t = Level(0, 0, 0);
    t.columns[3] = 0.7071f;
    t.columns[4] = 0.7071f;
    CHECK(!ReadView(t).has_value());
    t = Level(0, 0, 0);
    t.position[0] = std::nan("");
    CHECK(!ReadView(t).has_value());
}

found::Classes Classes() {
    found::Classes c;
    c.cameraEntity = 0x10;
    c.sequenceCamera = 0x20;
    c.deathCamera = 0x30;
    c.flyoverCamera = 0x40;
    return c;
}

// Held for death, for every camera that is not the player's third-person one,
// and let through only for that one.
void ThePoseIsHeldOffEveryCameraButThePlayers() {
    const found::Classes c = Classes();
    CHECK(held::For(c, {0x10, "CameraEntity", true}, false).empty());
    CHECK(!held::For(c, {0x10, "CameraEntity", true}, true).empty());
    CHECK(held::For(c, {0x10, "CameraEntity", false, "Mover"}, false).find("Mover") != std::string::npos);
    CHECK(held::For(c, {0x20, "SequenceCameraEntity", false}, false).find("cutscene") != std::string::npos);
    CHECK(held::For(c, {0x30, "DeathCameraEntity", false}, false).find("death") != std::string::npos);
    CHECK(!held::For(c, {0x40, "FlyoverCameraEntity", false}, false).empty());
    CHECK(held::For(c, {0x50, "OtherCamera", true}, false).find("OtherCamera") != std::string::npos);
    CHECK(!held::For(c, {0, "", true}, false).empty());
    CHECK(held::For(c, {0x10, "CameraEntity", true, "", true}, false).find("photo mode") != std::string::npos);
}

void TheGetterOfARecordIsRead() {
    // At RVA 0x1000: the record at 0x1107.
    const std::uint8_t code[8] = {
        0x48, 0x8D, 0x05, 0x00, 0x01, 0x00, 0x00,  // lea rax, [rip + 100h]
        0xC3,                                      // ret
    };
    CHECK(rtti::RecordOfGetter(code, 0x1000) == 0x1107u);
    const std::uint8_t other[8] = {
        0x48, 0x8B, 0x05, 0x00, 0x01, 0x00, 0x00,  // mov rax, [rip + 100h]
        0xC3,                                      // ret
    };
    CHECK(!rtti::RecordOfGetter(other, 0x1000).has_value());
}

// Discovery over an installed ds.exe, against what it found in the build it was
// written for. Each layout here was a fixed number in the backend before it was
// read from the game's own type records.
void InstalledGame(const std::string& path) {
    const cameraunlock::memory::MappedExe m = cameraunlock::memory::MapExe(path, cameraunlock::memory::PointersAt::HeaderImageBase);
    if (!m.Is64()) throw std::runtime_error("not a 64-bit PE file");
    const found::Found f = found::Discover(cameraunlock::memory::pe::Image(m.At(), m.PreferredBase()));
    std::printf("%s (TimeDateStamp 0x%08X): Orientation +0x%X, components +0x%X (count +0x%X, items +0x%X)\n", path.c_str(), m.TimeDateStamp(),
                f.entityTransform, f.entityComponents, f.componentArray.count, f.componentArray.items);
    if (m.TimeDateStamp() != 0x65B642B2) {
        std::printf("  no values are recorded for this build, so only that discovery succeeds is checked\n");
        return;
    }
    // Steam app 1850570, build 13300582.
    CHECK(f.entityTransform == 0xC8 && f.entityComponents == 0x90);
    CHECK(f.componentArray.count == 0 && f.componentArray.items == 8);
    CHECK(f.script.stackStride == 0x18 && f.script.stackField == 0 && f.script.stackCamera == 0x20);
    CHECK(f.script.deadBit == 7 && f.subjective.mask == 0x80);
    // Read off ds.exe +0x26A5119 (the photo update) and +0x2685FC1 (the subjective camera's bar, a tail jump to +0x26B2780).
    CHECK(f.photo.open == 0x1BD8 && f.photo.bar == 0x26B2780 && f.photo.subjectiveId == 0x2040BD48);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "decima_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("AProfileWithTheGameAloneIsRead", [] { AProfileWithTheGameAloneIsRead(); });
    uht::test::Run("WhatTheBackendDoesNotDoIsRefused", [] { WhatTheBackendDoesNotDoIsRefused(); });
    uht::test::Run("ACameraLookingAlongYIsLevelAndUnturned", [] { ACameraLookingAlongYIsLevelAndUnturned(); });
    uht::test::Run("TheSignsFollowTheSharedFrame", [] { TheSignsFollowTheSharedFrame(); });
    uht::test::Run("AViewGoesToTheSharedFrameAndBackUnchanged", [] { AViewGoesToTheSharedFrameAndBackUnchanged(); });
    uht::test::Run("ATransformThatIsNoCameraIsRefused", [] { ATransformThatIsNoCameraIsRefused(); });
    uht::test::Run("ThePoseIsHeldOffEveryCameraButThePlayers", [] { ThePoseIsHeldOffEveryCameraButThePlayers(); });
    uht::test::Run("TheGetterOfARecordIsRead", [] { TheGetterOfARecordIsRead(); });
    const char* exes = std::getenv("DECIMA_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in DECIMA_GAME_EXES: the installed-game check did not run.\n");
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
