// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Respawn backend without a game: what a profile may not say, the session gate, where the crosshair is moved to, how the Titan cockpit turns, and, when TITANFALL2_GAME_DIR names the game's
// folder, discovery on its client.dll and engine.dll mapped without running
// them. On the build titanfall-2-headtracking pinned (client.dll TimeDateStamp
// 0x5A271254, src/build_profile.cpp) discovery must land on what that mod
// verified in the game.

#include <Windows.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>

#include "backend_fatal.h"
#include "check.h"
#include "cockpit.h"
#include "crosshair_offset.h"
#include "dev_voice.h"
#include "discovery.h"
#include "eyes_discovery.h"
#include "eyes_math.h"
#include "image.h"
#include "profile.h"
#include "session.h"
#include "view_setup.h"

namespace {

using namespace uht::respawn;
using uht::Rot;
using uht::Vec3;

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

__declspec(noinline) bool SetsVoiceUp() { return GetTickCount64() != 0; }
__declspec(noinline) bool Drawn() { return GetCurrentProcessId() != 0; }
bool NotDrawn() { return false; }

// What keeps the game off the microphone stays when the backend itself cannot start.
void VoiceStaysOffWithoutTheBackend() {
    bool (*volatile voice)() = &SetsVoiceUp;
    bool (*volatile drawn)() = &Drawn;
    CHECK(voice() && drawn());
    static bool (*original)() = nullptr;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<std::uintptr_t>(&Drawn), &NotDrawn, &original, "a detour of the backend's");
    dev::MakeRefuse(reinterpret_cast<void*>(&SetsVoiceUp));
    CHECK(!voice() && !drawn());
    uht::BackendFatal(std::runtime_error("the profile did not load"));
    CHECK(!voice() && drawn());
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
    CHECK(Refuses(std::string(kMinimal) + "[ads]\naiming = \"player.a\"\n[vr]\nglass = [\"player.b\"]\n", "[vr] glass names what [ads] aiming does"));
    CHECK(Refuses(std::string(kMinimal) + "[vr]\nglass = [\"player.a\"]\n", "[vr] glass names what [ads] aiming does"));
    CHECK(profile::Parse(std::string(kMinimal) + "[ads]\naiming = \"player.a\"\n[vr]\nglass = [\"player.a\"]\nglass_from = 1.8\n", "test.toml").vr.glassFrom == 1.8);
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
        CHECK(g.Held("sp_training", 100, isPaused) == "a level is loading (sp_training)");
        CHECK(g.Held("sp_training", 1599, isPaused).find("is loading") != std::string::npos);
        CHECK(g.Held("sp_training", 1600, isPaused).empty());
        paused = true;
        CHECK(g.Held("sp_training", 1700, isPaused) == "the game is paused");
        CHECK(g.Tracks());
        paused = false;
        CHECK(g.Held("sp_training", 1800, isPaused).empty());
        const auto serial = g.LevelSerial();
        CHECK(g.Held("sp_crashsite", 1900, isPaused).find("is loading") != std::string::npos);
        CHECK(g.LevelSerial() == serial + 1);
        CHECK(g.Tracks());
        CHECK(g.Held("e3_demo", 9000, isPaused).find("not one the profile tracks") != std::string::npos);
        CHECK(!g.Tracks());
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

// Where a point fixed to the cockpit is drawn by a view, in a 1920x1080 picture.
struct Pixel {
    double x = 0, y = 0;
};

Pixel Drawn(const Vec3& inCockpit, const Vec3& cockpitOrigin, const Rot& cockpitAngles, const Vec3& eye, const Rot& view) {
    Vec3 point = inCockpit;
    Rot unused{};
    uht::source::CarryPose({}, {}, cockpitOrigin, cockpitAngles, point, unused);
    Pixel p;
    CHECK(uht::source::Project(point, eye, view, 90, 1920, 1080, p.x, p.y));
    return p;
}

void Cockpit() {
    using uht::test::Near;
    const Vec3 edges[] = {{40, 25, 15}, {40, -25, 15}, {40, 0, -20}};
    FramePose f;
    f.cleanOrigin = f.posedOrigin = {100, -200, 64};
    f.cleanAngles = {40, 170, 0};
    f.posedAngles = {15, -160, 12};
    // The game holds the cockpit at a fraction of the player's pitch and sways
    // it off the eye.
    const Vec3 origin{101.5, -201, 63};
    const Rot angles{16, 171, 1};
    {
        // It stays where it was in the picture.
        Vec3 o = origin;
        Rot a = angles;
        TurnCockpit(f, o, a);
        for (const Vec3& e : edges) {
            const Pixel before = Drawn(e, origin, angles, f.cleanOrigin, f.cleanAngles);
            const Pixel after = Drawn(e, o, a, f.posedOrigin, f.posedAngles);
            CHECK(Near(after.x, before.x, 1e-6) && Near(after.y, before.y, 1e-6));
        }
    }
    {
        // Left where the game put it, it slides across the picture.
        const Pixel before = Drawn(edges[0], origin, angles, f.cleanOrigin, f.cleanAngles);
        const Pixel left = Drawn(edges[0], origin, angles, f.posedOrigin, f.posedAngles);
        CHECK(std::abs(left.x - before.x) > 100);
    }
    {
        // A lean moves the eye and not the cockpit: the same turn, and the
        // cockpit placed the same, whatever the lean.
        Vec3 o = origin, leanedO = origin;
        Rot a = angles, leanedA = angles;
        TurnCockpit(f, o, a);
        FramePose leaned = f;
        leaned.posedOrigin = {108, -195, 66};
        TurnCockpit(leaned, leanedO, leanedA);
        CHECK(Near(leanedO.x, o.x, 1e-9) && Near(leanedO.y, o.y, 1e-9) && Near(leanedO.z, o.z, 1e-9));
        CHECK(Near(leanedA.pitch, a.pitch, 1e-9) && Near(leanedA.yaw, a.yaw, 1e-9) && Near(leanedA.roll, a.roll, 1e-9));
    }
    {
        // A head yaw on level ground turns the cockpit's yaw by as much.
        FramePose yawed;
        yawed.cleanAngles = {40, 30, 0};
        yawed.posedAngles = {40, 55, 0};
        Vec3 o{};
        Rot a{16, 30, 0};
        TurnCockpit(yawed, o, a);
        CHECK(Near(a.pitch, 16, 1e-6) && Near(a.yaw, 55, 1e-6) && Near(a.roll, 0, 1e-6));
    }
}

constexpr double kInch = 2.54, kHalfEyeCm = 3.2;

uht::vr::View Headset() {
    uht::vr::View v;
    v.id = 1;
    for (auto* const turn : {v.head.turn, v.eyes[0].fromHead.turn, v.eyes[1].fromHead.turn}) turn[0] = turn[1] = turn[2] = 0, turn[3] = 1;
    for (auto* const at : {v.head.at, v.eyes[0].fromHead.at, v.eyes[1].fromHead.at}) at[0] = at[1] = at[2] = 0;
    v.eyes[0].fromHead.at[0] = static_cast<float>(-kHalfEyeCm / 100), v.eyes[1].fromHead.at[0] = static_cast<float>(kHalfEyeCm / 100);
    v.eyes[0].fov = {-0.9f, 0.7f, 0.8f, -0.85f};
    v.eyes[1].fov = {-0.7f, 0.9f, 0.8f, -0.85f};
    return v;
}

// In the headset the window stays before the player's face, whatever the head and the mouse do.
void CockpitInside() {
    using uht::test::Near;
    const Vec3 edges[] = {{40, 25, 15}, {40, -25, 15}, {40, 0, -20}};
    const Vec3 eye{100, -200, 64};
    const Rot heads[] = {{0, 170, 0}, {0, -130, 0}, {-35, 170, 0}, {30, 110, 20}};
    // The aim's pitch and the fraction of it that the game gives the cockpit, and the aim off to the side of the body.
    const std::pair<Rot, double> aims[] = {{{0, 170, 0}, 0}, {{40, 170, 0}, 16}, {{-50, 195, 0}, -20}};
    for (const Rot& head : heads)
        for (const auto& [aim, pitch] : aims) {
            Vec3 o = eye;
            Rot a{pitch, aim.yaw, 0};
            TurnCockpitInside(eye, aim, head, o, a);
            CHECK(Near(o.x, eye.x, 1e-6) && Near(o.y, eye.y, 1e-6) && Near(o.z, eye.z, 1e-6));
            for (const Vec3& e : edges) {
                const Pixel ahead = Drawn(e, {}, {}, {}, {});
                const Pixel seen = Drawn(e, o, a, eye, head);
                CHECK(Near(seen.x, ahead.x, 1e-6) && Near(seen.y, ahead.y, 1e-6));
            }
        }
    {
        // The game's sway to the side is kept.
        Vec3 o = eye;
        Rot a{16, 173, 2};
        TurnCockpitInside(eye, {40, 170, 0}, {0, 90, 0}, o, a);
        CHECK(Near(a.pitch, 0, 1e-6) && Near(a.yaw, 93, 1e-6) && Near(a.roll, 2, 1e-6));
    }
    {
        // The head of a headset turned a quarter to the left, from a camera that looks down.
        uht::vr::View v = Headset();
        v.head.turn[1] = std::sqrt(0.5f), v.head.turn[3] = std::sqrt(0.5f);
        const Rot faces = eyes::AnglesOf(eyes::StandIn(eyes::CleanOf(eye, Rot{30, 0, 0}), v, std::nullopt).head);
        CHECK(Near(faces.pitch, 0, 1e-3) && Near(faces.yaw, 90, 1e-3) && Near(faces.roll, 0, 1e-3));
    }
    {
        // A second frame starts from the game's own placement and not from the last turn, and so does one without the headset.
        std::array<std::uint8_t, 0x190> setup{};
        const std::array<float, 6> game{100, -200, 64, 16, 170, 0};
        std::memcpy(setup.data() + 0x174, game.data(), sizeof(game));
        CockpitPlacement cockpit(CockpitFound{0x174, 0x180});
        const auto yaw = [&] {
            float f;
            std::memcpy(&f, setup.data() + 0x184, sizeof(f));
            return f;
        };
        for (int frame = 0; frame < 2; ++frame) {
            cockpit.PlaceInside(setup.data(), eye, {40, 170, 0}, {0, 120, 0});
            CHECK(Near(yaw(), 120, 1e-3));
        }
        cockpit.Place(setup.data(), std::nullopt);
        CHECK(std::memcmp(setup.data() + 0x174, game.data(), sizeof(game)) == 0);
    }
}

// The placement in a setup's bytes, as the main view's build finds it and as
// the game reads it afterwards.
void CockpitInTheSetup() {
    using uht::test::Near;
    using Six = std::array<float, 6>;
    const CockpitFound at{0x174, 0x180};
    std::array<std::uint8_t, 0x190> setup;
    setup.fill(0xCD);
    const auto write = [&](const Six& v) { std::memcpy(setup.data() + 0x174, v.data(), sizeof(v)); };
    const auto read = [&] {
        Six v;
        std::memcpy(v.data(), setup.data() + 0x174, sizeof(v));
        return v;
    };
    // The head turned 90 degrees left on level ground: what sits 2 inches ahead
    // of the eye and 1 to its left goes 2 to its left and 1 behind it.
    FramePose frame;
    frame.cleanOrigin = frame.posedOrigin = {10, 20, 30};
    frame.posedAngles = {0, 90, 0};
    const Six game{12, 21, 33, 5, 10, 0};
    const Six turned{9, 22, 33, 5, 100, 0};
    const auto matches = [&](const Six& want) {
        const Six got = read();
        bool same = true;
        for (std::size_t n = 0; n < got.size(); ++n) same = same && Near(got[n], want[n], 1e-4);
        return same;
    };
    CockpitPlacement cockpit(at);

    write(game);
    cockpit.Place(setup.data(), frame);
    CHECK(matches(turned));
    {
        // A picture built from a copy of the setup is clean, and the copy and
        // the frame's own setup hold the turn again after it.
        auto copy = setup;
        CHECK(cockpit.Unturn(copy.data()));
        Six inCopy;
        std::memcpy(inCopy.data(), copy.data() + 0x174, sizeof(inCopy));
        CHECK(inCopy == game);
        CHECK(matches(turned));
        cockpit.Return(copy.data());
        CHECK(copy == setup);
        // Another view's setup, with a placement of its own, is left alone.
        copy.fill(0x11);
        const auto other = copy;
        CHECK(!cockpit.Unturn(copy.data()));
        CHECK(copy == other);
    }
    // The main view built again before the game writes the placement again.
    cockpit.Place(setup.data(), frame);
    CHECK(matches(turned));
    // One drawn clean.
    cockpit.Place(setup.data(), std::nullopt);
    CHECK(read() == game);
    CHECK(!cockpit.Unturn(setup.data()));
    cockpit.Place(setup.data(), std::nullopt);
    CHECK(read() == game);
    // The game's next placement is its own, never taken for the last turn.
    cockpit.Place(setup.data(), frame);
    const Six next{12, 21, 34, 5, 10, 0};
    write(next);
    cockpit.Place(setup.data(), std::nullopt);
    CHECK(read() == next);

    for (std::size_t n = 0; n < setup.size(); ++n)
        if (n < 0x174 || n >= 0x18C) CHECK(setup[n] == 0xCD);
}

bool Near(const Vec3& a, double x, double y, double z) { return std::fabs(a.x - x) < 1e-3 && std::fabs(a.y - y) < 1e-3 && std::fabs(a.z - z) < 1e-3; }

// Source has x ahead, y to the left and z up, in inches, and a pitch that looks down.
void EyesInTheWorld() {
    const Vec3 at{100, 200, 50};
    const eyes::Lens lens = eyes::LensOf(uht::vr::Centred(Headset().eyes[0].fov));
    CHECK(std::fabs(lens.across - std::tan(0.9)) < 1e-6 && std::fabs(lens.up - std::tan(0.85)) < 1e-6);
    {
        // The camera looks 30 degrees down, and the player sits level.
        const auto s = eyes::StandIn(eyes::CleanOf(at, Rot{30, 0, 0}), Headset(), std::nullopt);
        const auto left = eyes::PassAt(s.eyes[0], lens), right = eyes::PassAt(s.eyes[1], lens);
        CHECK(Near(left.origin, 100, 200 + kHalfEyeCm / kInch, 50));
        CHECK(Near(right.origin, 100, 200 - kHalfEyeCm / kInch, 50));
        CHECK(std::fabs(left.angles.pitch) < 1e-3 && std::fabs(left.angles.yaw) < 1e-3 && std::fabs(left.angles.roll) < 1e-3);
    }
    {
        // 25 cm to the right and 10 up, and a quarter turn to the left.
        uht::vr::View v = Headset();
        v.head.at[0] = 0.25f, v.head.at[1] = 0.1f;
        v.head.turn[1] = std::sqrt(0.5f), v.head.turn[3] = std::sqrt(0.5f);
        const auto s = eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt);
        const auto left = eyes::PassAt(s.eyes[0], lens);
        CHECK(Near(left.origin, 100 - kHalfEyeCm / kInch, 200 - 25 / kInch, 50 + 10 / kInch));
        CHECK(std::fabs(left.angles.yaw - 90) < 1e-3);
    }
    {
        // Looking 40 degrees up, and then with the head tipped 15 degrees onto the left shoulder.
        const float up = 20 * 3.14159265f / 180, tip = 7.5f * 3.14159265f / 180;
        uht::vr::View v = Headset();
        v.head.turn[0] = std::sin(up), v.head.turn[3] = std::cos(up);
        const auto looksUp = eyes::PassAt(eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt).eyes[0], lens);
        CHECK(std::fabs(looksUp.angles.pitch + 40) < 1e-3 && std::fabs(looksUp.angles.roll) < 1e-3);
        v = Headset();
        v.head.turn[2] = std::sin(tip), v.head.turn[3] = std::cos(tip);
        const auto tipped = eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt);
        const auto left = eyes::PassAt(tipped.eyes[0], lens), right = eyes::PassAt(tipped.eyes[1], lens);
        // Source rolls to the right for more than zero. The left eye is the lower one.
        CHECK(std::fabs(left.angles.roll + 15) < 1e-3 && std::fabs(left.angles.pitch) < 1e-3);
        CHECK(left.origin.z < right.origin.z - 0.5);
    }
    CHECK(Near(eyes::Aside(at, Rot{0, 0, 0}, 2), 100, 198, 50));
    CHECK(Near(eyes::Along(at, Rot{90, 0, 0}, 10), 100, 200, 40));

    // Titanfall 2's client begins layers 0 to 7. The gun's display (1) and the target marks (7) are built for each eye too, and the hint (5)
    // and the crosshair (6) only for the last, so one of those in an earlier picture is a stray.
    for (const int layer : {1, 2, 3, 4, 7}) CHECK(kViewLayers >> layer & 1);
    for (const int layer : {0, 5, 6}) CHECK(!(kViewLayers >> layer & 1));
    CHECK(StrayLayers(0, 0b10011111) == 0);
    CHECK(StrayLayers(0, 0b01000100) == 0b01000000);
    CHECK(StrayLayers(0b100000000, 0b100000100) == 0);

    {
        // Three views over two frames of two eyes, as the game leaves them: the last eye's.
        using Matrices = std::array<std::uint8_t, eyes::kLastMatricesSize>;
        std::array<Matrices, 3> game{};
        std::vector<std::uint8_t*> views;
        for (auto& one : game) views.push_back(one.data());
        const auto holds = [&](int first) { return game[0][0] == first && game[1][5] == first + 1 && game[2][0x7F] == first + 2; };
        const auto draws = [&](int first) { for (int i = 0; i < 3; ++i) game[i].fill(static_cast<std::uint8_t>(first + i)); };
        eyes::LastMatrices<3> kept;
        draws(1);
        kept.Put(0, views);
        CHECK(holds(1));
        draws(10), kept.Keep(0, views);
        draws(20), kept.Keep(1, views);
        kept.Put(0, views);
        CHECK(holds(10));
        kept.Put(1, views);
        CHECK(holds(20));
        kept.Forget(0);
        kept.Put(0, views);
        CHECK(holds(20));
        kept.Forget();
        draws(30);
        kept.Put(1, views);
        CHECK(holds(30));
    }
    CHECK(eyes::AimsAtAll(false, 0) && eyes::AimsAtAll(false, 4) && eyes::AimsAtAll(false, 5) && !eyes::AimsAtAll(true, 0) && !eyes::AimsAtAll(false, 1) && !eyes::AimsAtAll(false, 6));

    // One mark in the headset, and one crosshair in 3D.
    CHECK(eyes::ShowsCrosshair(true, false) && !eyes::ShowsCrosshair(false, false));
    CHECK(!eyes::ShowsCrosshair(true, true) && !eyes::ShowsCrosshair(false, true));
}

void MarksOnThePanel() {
    const Vec3 at{0, 0, 0};
    const auto seen = [&](const uht::vr::View& v, const Vec3& point) {
        return eyes::Seen(point, eyes::PanelOf(eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt), v, 16.0 / 9));
    };
    const auto middle = seen(Headset(), {400, 0, 0});
    CHECK(!middle.behind && std::fabs(middle.x - 0.5) < 1e-6 && std::fabs(middle.y - 0.5) < 1e-6);
    // The panel is 2.8 m wide and 2 m away: its right edge is where 0.7 to the side for each 1 ahead is.
    const auto edge = seen(Headset(), {1000, -700, 700 * 9.0 / 16});
    CHECK(std::fabs(edge.x - 1) < 1e-5 && std::fabs(edge.y) < 1e-5);
    // It stays where it is while the head turns.
    uht::vr::View turned = Headset();
    turned.head.turn[1] = std::sin(0.3f), turned.head.turn[3] = std::cos(0.3f);
    const auto still = seen(turned, {1000, -700, 0});
    CHECK(std::fabs(still.x - 1) < 1e-5);
    // Leaned 25 cm to the right, what is straight ahead of the middle of the panel and as far as that stays on it, and what
    // is far off goes with the head.
    uht::vr::View leaned = Headset();
    leaned.head.at[0] = 0.25f;
    CHECK(std::fabs(seen(leaned, {200 / kInch, 0, 0}).x - 0.5) < 1e-5);
    CHECK(std::fabs(seen(leaned, {1e7, 0, 0}).x - (0.5 + 0.25 / 2.8)) < 1e-4);
    // Raised 20 cm, the panel stays: what is as much higher as the eyes are is where it was.
    uht::vr::View raised = Headset();
    raised.head.at[1] = 0.2f, raised.raise = 0.2f;
    CHECK(std::fabs(seen(raised, {200 / kInch, 0, 20 / kInch}).y - 0.5) < 1e-4);
    const auto behind = seen(Headset(), {-100, -10, 0});
    CHECK(behind.behind && behind.x > 1000);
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
        const CockpitFound k = FindCockpit(client, r);
        // SetUpView hands C_Titan_Cockpit's transform CViewRender +0x17C and
        // +0x188 to write (client.dll 0x35B126); the setup is at CViewRender +8.
        if (pinned) {
            CHECK(k.origin == 0x174);
            CHECK(k.angles == 0x180);
        }
        const CrosshairFound c = FindCrosshair(client, r.renderView);
        if (pinned) {
            CHECK(rva(client, c.submitter) == 0x15EF90);
            CHECK(rva(client, c.filler) == 0x158EB0);
            CHECK(c.transform == 0x38);
            CHECK(c.size == 0x08);
            CHECK(c.blockOrigin == 0x10);
        }
        const EyesFound y = FindEyes(client, r, c);
        CHECK(y.ownViews.size() >= 2);
        if (pinned) {
            CHECK(rva(client, y.prepare) == 0x36A060);
            CHECK((y.views == std::array<std::uint32_t, 3>{0xA13C0, 0xB55C0, 0x12ECC0}));
            CHECK(y.setUpSlot == 0x30);
            CHECK(rva(client, y.beginJobs) == 0x1982F0);
            CHECK(rva(client, y.hudElements) == 0x309EF0);
            CHECK(rva(client, y.endElements) == 0x309FC0);
            CHECK(rva(client, y.hint) == 0x54DB30);
            CHECK(rva(client, y.antiAliasing) == 0x36A3C0);
            CHECK(rva(client, y.exposure) == 0x367480);
            CHECK(rva(client, y.particles) == 0x28CBC0);
            CHECK(rva(client, y.scripts) == 0xF430);
            CHECK(y.effectsSlot == 0x10 && rva(client, y.effects) == 0x1B4D30);
            // The gun's, its effects' two and the cockpit's.
            CHECK(y.ownViews.size() == 4 && rva(client, y.ownViews[0]) == 0x22ABD00 && rva(client, y.ownViews[1]) == 0x22ABF00 &&
                  rva(client, y.ownViews[2]) == 0x22AC0C0 && rva(client, y.ownViews[3]) == 0x22AC2C0);
            CHECK((y.ownLenses == std::array<std::uint32_t, 2>{0xD8, 0xE0}));
            CHECK(y.shape == 0x10C);
            CHECK(rva(client, y.materialSystem) == 0x2E43FC0);
            CHECK(y.contextSlot == 0x3B8);
            CHECK(y.hudRect == 0x12EEB0);
            CHECK(y.drawsOn == 0x210 && y.clears == 0x70);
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
        const std::uint32_t disabled = FindNetvar(client, "m_weaponDisabled"), observer = FindNetvar(client, "m_iObserverMode");
        if (pinned) CHECK(disabled == 0x15A5 && observer == 0x2ABC);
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
        const ElementsFound n = FindElements(engine);
        if (pinned) CHECK(rva(engine, n.endFrame) == 0xFC210 && rva(engine, n.begun) == 0x12A266E4);
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("engine.dll: %s\n", e.what());
    }
    try {
        const Mapped materialsDll(dir + "\\bin\\x64_retail\\materialsystem_dx11.dll");
        const Image materials(materialsDll.Base());
        const MaterialsFound m = FindMaterials(materials);
        if (pinned) {
            CHECK(m.queued == 0x5E0);
            CHECK(rva(materials, m.queuedMethod) == 0x6FF00);
            CHECK(m.inner == 0x108);
            CHECK(rva(materials, m.queuedContext) == 0x1D13A8 && rva(materials, m.directContext) == 0x1D5498);
            CHECK(m.textureSize == 0x60);
            CHECK(m.handleSlot == 0x170);
            CHECK(rva(materials, m.textures) == 0x19B13D8);
            CHECK(rva(materials, m.firstHandle) == 0x21CB88);
        }
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("materialsystem_dx11.dll: %s\n", e.what());
    }
}

std::string ReadText(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void ShippedProfile() {
    const profile::Profile p = profile::Parse(ReadText(UHT_RESPAWN_PROFILES_DIR "/Titanfall2.toml"), "Titanfall2.toml");
    CHECK(p.exes.size() == 1 && p.exes[0] == "Titanfall2.exe");
    CHECK(p.anticheat && p.anticheat->size() == 1 && p.anticheat->front() == "fairfight");
    CHECK(uht::profile::PvpGatesHold(p.anticheat));
    CHECK(p.session.tracked == std::vector<std::string>{"sp_"});
    CHECK(p.session.multiplayer == std::vector<std::string>{"mp_"});
    CHECK(p.session.warmupMs == 1500);
    CHECK((p.refuseModules == std::vector<std::string>{"Northstar.dll", "r2ds.dll"}));
    CHECK(p.ads && p.ads->aiming.size() == 1 && p.ads->aiming.front() == "m_bZooming");
    CHECK(p.forwardStopM == 0.08);
    CHECK(p.hotkeys.aimMode == "Insert, Shift+Alt+U");
    CHECK(!p.lightAbsent.empty() && !p.firstPersonAbsent.empty());
}

}  // namespace

int main() {
    uht::test::Run("VoiceStaysOffWithoutTheBackend", [] { VoiceStaysOffWithoutTheBackend(); });
    uht::test::Run("ProfileRefusals", [] { ProfileRefusals(); });
    uht::test::Run("ShippedProfile", [] { ShippedProfile(); });
    uht::test::Run("Levels", [] { Levels(); });
    uht::test::Run("Gate", [] { Gate(); });
    uht::test::Run("Crosshair", [] { Crosshair(); });
    uht::test::Run("EyesInTheWorld", [] { EyesInTheWorld(); });
    uht::test::Run("MarksOnThePanel", [] { MarksOnThePanel(); });
    uht::test::Run("Cockpit", [] { Cockpit(); });
    uht::test::Run("CockpitInside", [] { CockpitInside(); });
    uht::test::Run("CockpitInTheSetup", [] { CockpitInTheSetup(); });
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
    return uht::test::Tally();
}
