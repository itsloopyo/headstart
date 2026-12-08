// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Respawn backend without a game: what a profile may not say, the session gate, where the crosshair is moved to, and, when TITANFALL2_GAME_DIR names the game's
// folder, discovery on its client.dll and engine.dll mapped without running
// them. On the build titanfall-2-headtracking pinned (client.dll TimeDateStamp
// 0x5A271254, src/build_profile.cpp) discovery must land on what that mod
// verified in the game.

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "check.h"
#include "crosshair_offset.h"
#include "discovery.h"
#include "image.h"
#include "profile.h"
#include "session.h"

namespace {

using namespace uht::respawn;

const char kMinimal[] = R"(schema = 1
[game]
exe = "Game.exe"
[session]
tracked = ["sp_"]
)";

bool Refuses(const std::string& text, const char* what) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(what) != std::string::npos) return true;
        std::printf("  threw \"%s\", not \"%s\"\n", e.what(), what);
        return false;
    }
    std::printf("  did not throw \"%s\"\n", what);
    return false;
}

void ProfileRefusals() {
    CHECK(profile::Parse(kMinimal, "test.toml").session.tracked.size() == 1);
    CHECK(Refuses("schema = 1\n[game]\nexe = \"Game.exe\"\n", "has no [session]"));
    CHECK(Refuses("schema = 1\n[game]\nexe = \"Game.exe\"\n[session]\ntracked = []\n", "names no level prefix"));
    CHECK(Refuses("schema = 1\n[game]\nexe = \"Game.exe\"\n[session]\ntracked = [\"\"]\n", "empty prefix"));
    CHECK(Refuses("schema = 1\n[game]\nexe = \"Game.exe\"\n[session]\ntracked = [\"SP_\"]\n", "not lower case"));
    CHECK(Refuses(std::string(kMinimal) + "warmup_ms = -1\n", "warmup_ms"));
    CHECK(Refuses(std::string(kMinimal) + "levels = [\"sp_\"]\n", "levels"));
    CHECK(Refuses(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"player.m_bZooming\"\n", "takes no [[gate]]"));
    CHECK(Refuses(std::string(kMinimal) + "[ads]\naiming = \"m_bZooming\"\n", "player.<networked variable>"));
    CHECK(Refuses(std::string(kMinimal) + "[ads]\naiming = \"player.m bZooming\"\n", "player.<networked variable>"));
    CHECK(Refuses(std::string(kMinimal) + "[ads]\naiming = [\"player.a\", \"player.b\"]\n", "names one player variable"));
    CHECK(Refuses(std::string(kMinimal) + "[ads]\naiming = \"player.a\"\nforward_stop_m = 2\n", "forward_stop_m"));
    CHECK(Refuses(std::string(kMinimal) + "[zoom]\nbase = \"player.m_flFov\"\n", "reads no [zoom] base"));
    CHECK(Refuses(std::string(kMinimal) + "[absent]\nhat = \"none\"\n", "hat"));
}

void Levels() {
    CHECK(LevelOf("maps/sp_training.bsp") == "sp_training");
    CHECK(LevelOf("maps\\SP_Crashsite.bsp") == "sp_crashsite");
    CHECK(LevelOf("mp_lobby") == "mp_lobby");
    CHECK(LevelOf("") == "");
    CHECK(LevelOf(nullptr) == "");
}

void Gate() {
    SessionRules rules{{"sp_"}, {"mp_"}, 1500};
    bool paused = false;
    const auto isPaused = [&paused] { return paused; };
    {
        SessionGate g(rules);
        CHECK(g.Held("", 0, isPaused) == "no level is loaded");
        CHECK(g.Held("sp_training", 100, isPaused).find("is loading") != std::string::npos);
        CHECK(g.Held("sp_training", 1599, isPaused).find("is loading") != std::string::npos);
        CHECK(g.Held("sp_training", 1600, isPaused).empty());
        paused = true;
        CHECK(g.Held("sp_training", 1700, isPaused) == "the game is paused");
        paused = false;
        CHECK(g.Held("sp_training", 1800, isPaused).empty());
        const auto serial = g.LevelSerial();
        CHECK(g.Held("sp_crashsite", 1900, isPaused).find("is loading") != std::string::npos);
        CHECK(g.LevelSerial() == serial + 1);
        CHECK(g.Held("e3_demo", 9000, isPaused).find("not one the profile tracks") != std::string::npos);
        // The reason is kept between frames, so a change of level with the
        // same reason must still name the new level.
        CHECK(g.Held("e4_demo", 9100, isPaused) == "the level e4_demo is not one the profile tracks");
        CHECK(g.Held("e4_demo", 9200, isPaused) == "the level e4_demo is not one the profile tracks");
    }
    {
        // The pause is not asked while the level holds the pose off anyway.
        SessionGate g(rules);
        bool asked = false;
        g.Held("mp_lobby", 0, [&asked] { return asked = true; });
        CHECK(!asked);
        CHECK(g.Latched());
        CHECK(g.Held("sp_training", 99999, isPaused).find("multiplayer level mp_lobby") != std::string::npos);
        CHECK(g.Held("", 199999, isPaused).find("multiplayer level mp_lobby") != std::string::npos);
    }
    {
        SessionGate g(rules);
        CHECK(g.Held("sp_training", 0, isPaused).find("is loading") != std::string::npos);
        g.Latch("Northstar.dll is loaded");
        CHECK(g.Held("sp_training", 99999, isPaused) == "Northstar.dll is loaded");
    }
}

void Crosshair() {
    using uht::test::Near;
    const double reachCm = 10000;  // the default [reticle] distance
    FramePose f;
    f.fovDeg = 90;
    {
        const auto o = CrosshairOffset(f, reachCm, 1920, 1080);
        CHECK(Near(o[0], 0, 1e-3) && Near(o[1], 0, 1e-3));
    }
    {
        // Source's yaw is positive to the left: the head turned left puts the
        // aim to the right of the centre, by the pinhole's tangent.
        f.posedAngles = {0, 10, 0};
        const auto o = CrosshairOffset(f, reachCm, 1920, 1080);
        CHECK(Near(o[0], 960 * std::tan(10 * 3.14159265358979323846 / 180), 1e-2));
        CHECK(Near(o[1], 0, 1e-3));
    }
    {
        // Pitch is positive down: looking down puts the aim above the centre,
        // scaled by the frame's width as Project scales both axes.
        f.posedAngles = {10, 0, 0};
        const auto o = CrosshairOffset(f, reachCm, 1920, 1080);
        CHECK(Near(o[0], 0, 1e-3));
        CHECK(Near(o[1], -960 * std::tan(10 * 3.14159265358979323846 / 180), 1e-2));
    }
    {
        // A lean 10 inches to the left (Source +y) with the view straight:
        // the aim 100 inches out lands 10/100 of the half width to the right.
        f.posedAngles = {};
        f.posedOrigin = {0, 10, 0};
        const auto o = CrosshairOffset(f, 254, 1920, 1080);
        CHECK(Near(o[0], 96, 1e-3) && Near(o[1], 0, 1e-3));
    }
    {
        // Behind the posed view: four frames off the picture.
        f.posedOrigin = {};
        f.posedAngles = {0, 180, 0};
        const auto o = CrosshairOffset(f, reachCm, 1920, 1080);
        CHECK(o[0] == 1920 * 4 && o[1] == 1080 * 4);
    }
}

struct Mapped {
    HMODULE module = nullptr;
    explicit Mapped(const std::string& path) {
        module = LoadLibraryExA(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!module) throw std::runtime_error("cannot map " + path);
    }
    ~Mapped() { FreeLibrary(module); }
    std::uintptr_t Base() const { return reinterpret_cast<std::uintptr_t>(module); }
    std::uint32_t Stamp() const {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
        return reinterpret_cast<const IMAGE_NT_HEADERS64*>(Base() + dos->e_lfanew)->FileHeader.TimeDateStamp;
    }
};

void InstalledGame(const std::string& dir) {
    const Mapped clientDll(dir + "\\bin\\x64_retail\\client.dll");
    const Mapped engineDll(dir + "\\bin\\x64_retail\\engine.dll");
    const Image client(clientDll.Base()), engine(engineDll.Base());
    const bool pinned = clientDll.Stamp() == 0x5A271254u;
    if (!pinned) std::printf("client.dll TimeDateStamp 0x%X is not the build read; discovery is checked, not its offsets\n", clientDll.Stamp());
    const auto rva = [](const Image& image, Va va) { return static_cast<std::uint32_t>(va - image.Base()); };
    try {
        const RenderFound r = FindRender(client);
        if (pinned) {
            CHECK(rva(client, r.vtable) == 0x9287A8);
            CHECK(rva(client, r.render) == 0x35A8E0);
            CHECK(rva(client, r.renderView) == 0x3723B0);
            CHECK(rva(client, r.updater) == 0x35A500);
            CHECK(rva(client, r.buildRenderView) == 0x359250);
            CHECK(rva(client, r.mainBuildReturn) == 0x35A546);
            CHECK(r.mainView == 0x12ECC0);
            CHECK(r.origin == 0xE4);
            CHECK(r.angles == 0xF0);
            CHECK(r.tanFov == 0xD4);
        }
        const CrosshairFound c = FindCrosshair(client, r.renderView);
        if (pinned) {
            CHECK(rva(client, c.submitter) == 0x15EF90);
            CHECK(rva(client, c.filler) == 0x158EB0);
            CHECK(c.transform == 0x38);
            CHECK(c.size == 0x08);
            CHECK(c.blockOrigin == 0x10);
        }
        // titanfall-2-headtracking src/world_marker_hook.h and
        // src/build_profile.cpp (trace_line_rva, the interface at 0xc3d9c0).
        const WorldToScreenFound w = FindWorldToScreen(client, r.vtable);
        if (pinned) {
            CHECK(rva(client, w.function) == 0x19A9F0);
            CHECK(w.getterSlot == 0x70);
        }
        const AimTraceFound t = FindAimTrace(client);
        if (pinned) {
            CHECK(rva(client, t.engineTrace) == 0xC3D9C0);
            CHECK(rva(client, t.wrapper) == 0x348AE0);
            CHECK(rva(client, t.traceLine) == 0x158E40);
            CHECK(t.mask == 0x1400B);
            CHECK(t.endpos == 0x10);
            CHECK(t.fraction == 0x30);
        }
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("client.dll: %s\n", e.what());
    }
    try {
        const std::uint32_t zooming = FindNetvar(client, "m_bZooming");
        if (pinned) CHECK(zooming == 0x1698);
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("m_bZooming: %s\n", e.what());
    }
    try {
        // In the game the vtable is read off the interface CreateInterface
        // hands out; mapped without running, it is found by its RTTI.
        const std::vector<Va> vtables = engine.Vtables(".?AVCEngineClient@@");
        CHECK(vtables.size() == 1);
        const EngineFound e = FindEngine(engine, vtables.at(0));
        if (pinned) {
            CHECK(rva(engine, e.getLevelName) == 0x52140);
            CHECK(rva(engine, e.isPaused) == 0x53810);
        }
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("engine.dll: %s\n", e.what());
    }
}

}  // namespace

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "respawn_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("ProfileRefusals", [] { ProfileRefusals(); });
    uht::test::Run("Levels", [] { Levels(); });
    uht::test::Run("Gate", [] { Gate(); });
    uht::test::Run("Crosshair", [] { Crosshair(); });
    if (const char* dir = std::getenv("TITANFALL2_GAME_DIR")) {
        try {
            InstalledGame(dir);
        } catch (const std::exception& e) {
            CHECK(false);
            std::printf("installed game: %s\n", e.what());
        }
    } else {
        std::printf("TITANFALL2_GAME_DIR is not set; discovery on the installed game is not run\n");
    }
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
