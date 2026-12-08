// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "check.h"
#include "discover.h"
#include "profile.h"
#include "volition_math.h"
#include "../../common/tests/profile_dirs.h"

using namespace uht::volition;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;
using uht::test::Throws;

namespace {

bool Close(V3 a, V3 b, double tolerance = 1e-4) {
    return Near(a.x, b.x, tolerance) && Near(a.y, b.y, tolerance) && Near(a.z, b.z, tolerance);
}

// The game's rows for a camera looking down +z with y up: right is +x.
Basis Ahead() { return {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; }

void APointGoesIntoTheSharedFrame() {
    const Vec3 p = ToSharedPoint({1, 2, 3});
    CHECK(Near(p.x, 300) && Near(p.y, 100) && Near(p.z, 200));
    CHECK(Close(FromSharedPoint(p), {1, 2, 3}));
}

void TheGameLookingDownZIsSharedYawZero() {
    const Rot r = ToSharedRotation(Ahead());
    CHECK(Near(r.yaw, 0, 1e-4) && Near(r.pitch, 0, 1e-4) && Near(r.roll, 0, 1e-4));
    const Basis b = FromSharedRotation(r);
    CHECK(Close(b.right, {1, 0, 0}) && Close(b.up, {0, 1, 0}) && Close(b.forward, {0, 0, 1}));
    CHECK(IsRotation(Ahead()));
}

// Shared yaw turns towards shared +Y, the game's +x: right.
void AYawRightTurnsTowardsTheRight() {
    Rot r;
    r.yaw = 90;
    const Basis b = FromSharedRotation(r);
    CHECK(Close(b.forward, {1, 0, 0}));
    CHECK(Close(b.right, {0, 0, -1}));
    CHECK(Close(b.up, {0, 1, 0}));
    CHECK(IsRotation(b));
}

void APitchUpRaisesTheForwardRow() {
    Rot r;
    r.pitch = 30;
    const Basis b = FromSharedRotation(r);
    CHECK(Near(b.forward.y, 0.5, 1e-5));
    CHECK(b.up.z < 0);
    CHECK(IsRotation(b));
}

void ARollRightLowersTheRightRow() {
    Rot r;
    r.roll = 20;
    const Basis b = FromSharedRotation(r);
    CHECK(b.right.y < 0);
    CHECK(IsRotation(b));
    CHECK(Near(ToSharedRotation(b).roll, 20, 1e-3));
}

void AnyViewSurvivesTheRoundTrip() {
    for (double yaw : {-170.0, -45.0, 0.0, 33.0, 120.0})
        for (double pitch : {-60.0, -5.0, 0.0, 40.0})
            for (double roll : {-25.0, 0.0, 10.0}) {
                Rot r;
                r.yaw = yaw;
                r.pitch = pitch;
                r.roll = roll;
                const Rot back = ToSharedRotation(FromSharedRotation(r));
                CHECK(Near(back.yaw, yaw, 1e-3) && Near(back.pitch, pitch, 1e-3) && Near(back.roll, roll, 1e-3));
            }
}

void AMirroredOrSkewedBasisIsNoRotation() {
    Basis mirrored = Ahead();
    mirrored.right = {-1, 0, 0};
    CHECK(!IsRotation(mirrored));
    Basis skewed = Ahead();
    skewed.up = {0.3f, 0.95f, 0};
    CHECK(!IsRotation(skewed));
}

std::string Profiles() { return UHT_VOLITION_PROFILES; }

void EveryShippedProfileLoads() {
    int n = 0;
    for (const auto& e : ShippedProfiles(Profiles())) {
        if (e.path().extension() != ".toml") continue;
        std::ifstream in(e.path());
        std::stringstream s;
        s << in.rdbuf();
        try {
            profile::Parse(s.str(), e.path().filename().string());
            ++n;
        } catch (const std::exception& ex) {
            CHECK(false);
            std::printf("%s: %s\n", e.path().filename().string().c_str(), ex.what());
        }
    }
    CHECK(n > 0 || ShippedProfileDirs(Profiles()).empty());
}

void AProfileNamesNoPathIntoTheGame() {
    const std::string head = "schema = 1\n[game]\nname = \"G\"\nengine = \"volition\"\nexe = \"g.exe\"\n";
    CHECK(!Throws([&] { profile::Parse(head, "ok"); }));
    CHECK(Throws([&] { profile::Parse(head + "[ads]\naiming = \"a.b\"\n", "ads"); }));
    CHECK(Throws([&] { profile::Parse(head + "[[gate]]\nunless = \"a.b\"\n", "gate"); }));
    CHECK(Throws([&] { profile::Parse(head + "[collision]\nradius_cm = 20\n", "collision"); }));
    CHECK(Throws([&] { profile::Parse(head + "[absent]\nhead = \" \"\n", "blank"); }));
    CHECK(Throws([&] { profile::Parse(head + "[absent]\nlean = \"x\"\n", "unknown"); }));
    CHECK(Throws([&] { profile::Parse(head + "no_such_key = 1\n", "key"); }));
    CHECK(profile::Parse(head + "[absent]\nlight-follow = \"no torch\"\n", "light").absent.at("light-follow") == "no torch");
}

// What each installed game's code was read to hold (Steam builds of
// 2026-11-11), so discovery is checked against it at the base each asks for.
void InstalledGame(const std::string& path) {
    const HMODULE module = LoadLibraryExA(path.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) throw std::runtime_error("could not map " + path);
    // An image resource maps with the low bits of its handle set.
    const Image image(reinterpret_cast<std::uintptr_t>(module) & ~std::uintptr_t{3}, false);
    const std::uintptr_t base = image.Base();
    const std::string name = path.substr(path.find_last_of("\\/") + 1);
    const auto rva = [&](Va va) { return va - base; };
    const Found f = Discover(image);
    std::printf("%s: camera %s, reticle %s, %zu view setups\n", name.c_str(), uht::source::Hex(rva(f.camera.position)).c_str(),
                uht::source::Hex(rva(f.reticle.update)).c_str(), f.scene.setups.size());
    if (name == "sr_hv.exe") {
        CHECK(rva(f.camera.position) == 0x1911630 && rva(f.camera.right) == 0x1911650 && f.camera.rowBytes == 0x10 && rva(f.camera.fov) == 0x19116B0);
        CHECK(rva(f.reticle.update) == 0xAF1200);
        CHECK(rva(f.reticle.offsetX) == 0x625850 && rva(f.reticle.offsetY) == 0x625870);
        CHECK(rva(f.reticle.width) == 0x1913020 && rva(f.reticle.height) == 0x1913024);
        CHECK(rva(f.reticle.convertY) == 0xCFC550 && rva(f.reticle.convertYReturn) == 0xAF1794);
        CHECK(f.scene.setups.size() == 1 && rva(f.scene.setups[0]) == 0x2342B0);
        CHECK(rva(f.play.cutsceneState) == 0x67F68F0);
        CHECK(rva(f.play.cutscenePlaying) == 0xAD33D0 && rva(f.play.cutsceneExiting) == 0xAD30A0);
        CHECK(rva(f.play.localPlayer) == 0x64291B0);
        CHECK(rva(f.play.characterDead) == 0x630C10);
    } else if (name == "SaintsRowTheThird_DX11.exe") {
        CHECK(rva(f.camera.position) == 0x43CFD40 && rva(f.camera.right) == 0x43CFD60 && f.camera.rowBytes == 0x10 && rva(f.camera.fov) == 0x43CFDC0);
        CHECK(rva(f.reticle.update) == 0x3F6C60);
        CHECK(rva(f.reticle.offsetX) == 0x5752A0 && rva(f.reticle.offsetY) == 0x5752C0);
        CHECK(rva(f.reticle.width) == 0xEF0298 && rva(f.reticle.height) == 0xEF029C);
        CHECK(rva(f.reticle.convertY) == 0xA91590);
        CHECK(rva(f.scene.viewCopy) == 0x1DFF20);
        CHECK(f.scene.setups.size() == 2);
        CHECK(std::find(f.scene.setups.begin(), f.scene.setups.end(), base + 0x1E01F0) != f.scene.setups.end());
        CHECK(std::find(f.scene.setups.begin(), f.scene.setups.end(), base + 0x1E1850) != f.scene.setups.end());
        CHECK(rva(f.play.cutsceneState) == 0x4542AC0);
        CHECK(rva(f.play.cutscenePlaying) == 0x31F380 && rva(f.play.cutsceneExiting) == 0x31F550);
        CHECK(rva(f.play.localPlayer) == 0x563637C);
        CHECK(rva(f.play.characterDead) == 0x56E960);
    } else if (name == "SaintsRowTheThird.exe") {
        CHECK(rva(f.camera.position) == 0xFC8740 && rva(f.camera.right) == 0xFC8760 && f.camera.rowBytes == 0x10 && rva(f.camera.fov) == 0xFC87C0);
        CHECK(rva(f.reticle.update) == 0x3F7C80);
        CHECK(rva(f.reticle.offsetX) == 0x575E30 && rva(f.reticle.offsetY) == 0x575E50);
        CHECK(rva(f.reticle.width) == 0xEEC288 && rva(f.reticle.height) == 0xEEC28C);
        CHECK(rva(f.reticle.convertY) == 0xA23210);
        CHECK(rva(f.scene.viewCopy) == 0x1DFCA0);
        CHECK(f.scene.setups.size() == 2);
        CHECK(std::find(f.scene.setups.begin(), f.scene.setups.end(), base + 0x1E14A0) != f.scene.setups.end());
        CHECK(std::find(f.scene.setups.begin(), f.scene.setups.end(), base + 0x1E2B00) != f.scene.setups.end());
        CHECK(rva(f.play.cutsceneState) == 0x113B520);
        CHECK(rva(f.play.cutscenePlaying) == 0x3205D0 && rva(f.play.cutsceneExiting) == 0x3207A0);
        CHECK(rva(f.play.localPlayer) == 0x222EDFC);
        CHECK(rva(f.play.characterDead) == 0x56F4F0);
    } else {
        CHECK(false);
        std::printf("%s is no game these tests know\n", name.c_str());
    }
}

// The reticle stays where the HUD put it while the drawn view is the clean
// one, and a head turned right draws the clean aim left of it; above the
// widest aspect the vertical FOV no longer narrows.
void TheReticleShowsWhereTheCleanAimIs() {
    const Basis clean = Ahead();
    const ReticlePlace same = PlaceReticle(clean, clean, 70.0f, 1920, 1080, 30, 5, -7);
    CHECK(same.offsetX == 5 && same.offsetY == -7);
    CHECK(Near(same.cleanX, 965, 1e-9) && Near(same.cleanY, 517, 1e-9));
    Rot right = ToSharedRotation(clean);
    right.yaw += 10;
    const ReticlePlace turned = PlaceReticle(clean, FromSharedRotation(right), 70.0f, 1920, 1080, 30, 0, 0);
    CHECK(turned.drawnX < 960 - 100 && Near(turned.drawnY, 1080 / 2.0 - 30, 1.0));
    CHECK(turned.offsetX == RoundOffset(turned.drawnX - 960));
    // tan(35) * 960 / tan(10) is where 10 degrees lands at 16:9 (f = 960 / tan(35)).
    CHECK(Near(960 - turned.drawnX, 960 / std::tan(35 / kDeg) * std::tan(10 / kDeg), 1.0));
    // At 32:9 the height's FOV is the 2.4:1 one's, so the same turn lands
    // further out than the width alone would put it.
    const ReticlePlace wide = PlaceReticle(clean, FromSharedRotation(right), 70.0f, 5120, 1440, 0, 0, 0);
    const double f = 720 / (std::tan(35 / kDeg) / kWidestAspect);
    CHECK(Near(2560 - wide.drawnX, f * std::tan(10 / kDeg), 1.0));
    // Turned 150 degrees right: behind the drawn view, off the screen to the left.
    right.yaw += 140;
    const ReticlePlace behind = PlaceReticle(clean, FromSharedRotation(right), 70.0f, 1920, 1080, 0, 0, 0);
    CHECK(behind.drawnX == 960 - 8.0 * 1920 && behind.drawnY == 540);
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "volition_tests.prerelease.inc"
#endif

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    uht::test::Run("APointGoesIntoTheSharedFrame", [] { APointGoesIntoTheSharedFrame(); });
    uht::test::Run("TheGameLookingDownZIsSharedYawZero", [] { TheGameLookingDownZIsSharedYawZero(); });
    uht::test::Run("AYawRightTurnsTowardsTheRight", [] { AYawRightTurnsTowardsTheRight(); });
    uht::test::Run("APitchUpRaisesTheForwardRow", [] { APitchUpRaisesTheForwardRow(); });
    uht::test::Run("ARollRightLowersTheRightRow", [] { ARollRightLowersTheRightRow(); });
    uht::test::Run("AnyViewSurvivesTheRoundTrip", [] { AnyViewSurvivesTheRoundTrip(); });
    uht::test::Run("AMirroredOrSkewedBasisIsNoRotation", [] { AMirroredOrSkewedBasisIsNoRotation(); });
    uht::test::Run("TheReticleShowsWhereTheCleanAimIs", [] { TheReticleShowsWhereTheCleanAimIs(); });
    uht::test::Run("EveryShippedProfileLoads", [] { EveryShippedProfileLoads(); });
    uht::test::Run("AProfileNamesNoPathIntoTheGame", [] { AProfileNamesNoPathIntoTheGame(); });
    const char* exes = std::getenv("VOLITION_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in VOLITION_GAME_EXES: the installed-game check did not run.\n");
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
