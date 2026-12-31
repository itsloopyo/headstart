// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Respawn backend without a game: what a profile may not say, the session gate, where the crosshair is moved to, how the Titan cockpit turns, and, when TITANFALL2_GAME_DIR names the game's
// folder, discovery on its client.dll and engine.dll mapped without running
// them. On the build titanfall-2-headtracking pinned (client.dll TimeDateStamp
// 0x5A271254, src/build_profile.cpp) discovery must land on what that mod
// verified in the game.

#include <Windows.h>

#include <algorithm>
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
#include "eye_place.h"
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
    CHECK(profile::Parse(kMinimal, "test.toml").vr.eyeUpM == 0);
    CHECK((profile::Parse(std::string(kMinimal) + "[vr]\neye_up_m = 0.12\n", "test.toml").vr.eyeUpM == 0.12));
    CHECK(Refuses(std::string(kMinimal) + "[vr]\neye_up_m = 0.4\n", "[vr] eye_up_m must be metres from 0 to 0.3"));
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

constexpr auto kGoes = [](const ::cameraunlock::unreal::FVector&, const ::cameraunlock::unreal::FVector& way) { return way; };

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
        const Rot faces = eyes::AnglesOf(eyes::StandIn(eyes::CleanOf(eye, Rot{30, 0, 0}), v, std::nullopt, 0, kGoes).head);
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

using FVector = ::cameraunlock::unreal::FVector;

bool Is(double a, double b) { return std::fabs(a - b) < 1e-6; }

// A trace of a world with a ceiling `over` inches up from x = `from` on, solid above that, and a wall that is solid from y = `wall`.
eyes::Trace Room(double over, double from, double wall = 1e9) {
    return [=](const Vec3& a, const Vec3& b, float half, eyes::Stops) {
        const auto inside = [&](double t) {
            const double x = a.x + (b.x - a.x) * t, y = a.y + (b.y - a.y) * t, z = a.z + (b.z - a.z) * t;
            return (x + half > from && z + half > over) || y + half > wall;
        };
        constexpr int kSteps = 4000;
        for (int k = 0; k <= kSteps; ++k)
            if (inside(static_cast<double>(k) / kSteps)) return std::max(0, k - 1) / static_cast<double>(kSteps);
        return 1.0;
    };
}

// The profile's 12 cm and the player's 20 on top, on foot. In a Titan and where the game has set the view only the player's are
// left, and with the sights up neither, let go no faster than 90 cm/s.
void EyesRise() {
    const eyes::Player foot, titan{true}, sights{false, true}, watched{false, false, 5}, titanSights{true, true}, scripted{false, false, 0, true}, crouched{false, false, 0, false, true};
    const eyes::Trace open = [](const Vec3&, const Vec3&, float, eyes::Stops) { return 1.0; };
    const FVector still{0, 0, 0};
    for (const double players : {0.0, 20.0}) {
        const double all = 12 + players;
        eyes::EyePlace place;
        double now = 1000, last = 0, fastest = 0;
        const auto after = [&](const std::optional<eyes::Player>& p, double ms) {
            fastest = 0;
            for (const double until = now + ms; now < until;) {
                now += 10;
                const double up = place.Up(still, p, 12, players, open, now);
                fastest = std::max(fastest, std::fabs(up - last) * 100);
                last = up;
            }
            return last;
        };
        last = place.Up(still, foot, 12, players, open, now);
        CHECK(Is(last, all));
        CHECK(Is(after(scripted, 400), players) && Is(after(foot, 400), all));
        CHECK(Is(after(crouched, 400), players) && fastest < 60.5 && Is(after(foot, 400), all));
        CHECK(Is(after(sights, 700), 0) && fastest < 90.5 && fastest > 80);
        CHECK(Is(after(foot, 700), all) && fastest < 90.5);
        CHECK(Is(after(titan, 400), players) && Is(after(foot, 400), all));
        CHECK(Is(after(watched, 400), players) && Is(after(foot, 400), all));
        // Nothing is kept of the player before, who had the sights up.
        after(sights, 700);
        CHECK(Is(after(std::nullopt, 700), players) && Is(after(foot, 700), all));
        CHECK(Is(after(titanSights, 700), 0));
    }
}

// What is solid at x and z, in cm.
using Solid = std::function<bool(double x, double z)>;
eyes::Trace World(const Solid& solid) {
    return [solid](const Vec3& a, const Vec3& b, float, eyes::Stops) {
        const double length = std::hypot(b.x - a.x, b.y - a.y, b.z - a.z) * kInch;
        const int steps = std::max(2, static_cast<int>(length * 4));
        for (int k = 0; k <= steps; ++k) {
            const double t = static_cast<double>(k) / steps;
            if (solid((a.x + (b.x - a.x) * t) * kInch, (a.z + (b.z - a.z) * t) * kInch)) return std::max(0, k - 1) / static_cast<double>(steps);
        }
        return 1.0;
    };
}
bool Meets(double x, double z, double aside, double over, double under, double x0, double x1, double z0, double z1) {
    return x + aside > x0 && x - aside < x1 && z + over > z0 && z - under < z1;
}

// Runs, jumps and double jumps past openings, sills, pipes and awnings, and stairs under a ceiling that goes down with them. With
// the player's setting at 0 the eyes never move. With it at 30 they go down no faster than 180 cm/s but where they would be in
// something, up no faster than 90, and are never in it.
void EyesPastLowThings() {
    struct Box { double x0, x1, z0, z1; };
    const double half = 3 * kInch, slope = std::tan(33 * 3.14159265 / 180);
    const std::vector<std::vector<Box>> places{{{1200, 1230, 220, 500}}, {{1200, 2500, 300, 340}}, {{1200, 1230, 0, 120}, {1200, 1230, 260, 600}}, {{1200, 1220, 280, 300}}, {{900, 1300, 240, 260}}, {{1200, 1230, 190, 500}}};
    int went = 0, lowered = 0;
    const auto walk = [&](const auto& path, const auto& solid, const auto& body, double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) if (body(path(t).first, path(t).second)) return;
        for (const double fps : {30.0, 90.0, 120.0}) for (const double players : {0.0, 30.0}) {
            const eyes::Trace room = World([&](double x, double z) { return solid(x, z, half); });
            eyes::EyePlace place;
            double last = 12 + players;
            bool steps = false, inside = false, moved = false;
            for (int i = 0; i < seconds * fps; ++i) {
                const auto [x, z] = path(i / fps);
                const double up = place.Up({x, 0, z}, eyes::Player{}, 12, players, room, 1000 + i * 1000 / fps), step = up - last;
                steps |= step > 90 / fps + 0.01 || (step < -180 / fps - 0.01 && !solid(x, z + last + 1.3, half));
                inside |= solid(x, z + up, half);
                moved |= std::fabs(up - 12 - players) > 1e-9;
                last = up;
            }
            CHECK(!steps && !inside);
            if (players == 0) CHECK(!moved);
            else lowered += moved;
            ++went;
        }
    };
    for (const auto& boxes : places) {
        const auto solid = [&](double x, double z, double h) { return std::any_of(boxes.begin(), boxes.end(), [&](const Box& b) { return Meets(x, z, h, h, h, b.x0, b.x1, b.z0, b.z1); }); };
        // The box the game keeps out of the world, from the camera.
        const auto body = [&](double x, double z) { return std::any_of(boxes.begin(), boxes.end(), [&](const Box& b) { return Meets(x, z, 16 * kInch, 12 * kInch, 60 * kInch, b.x0, b.x1, b.z0, b.z1); }); };
        for (const double speed : {300.0, 600.0}) for (double at = 0.2; at < 3; at += 0.3) for (const double again : {9.0, 0.35}) {
            const auto path = [&](double t) {
                constexpr double kFloor = 60 * kInch, kUp = 450, kFalls = 1900;
                double rise = 0;
                if (t > at) {
                    double s = t - at, from = 0;
                    if (s >= again) from = kUp * again - kFalls * again * again / 2, s -= again;
                    rise = std::max(0.0, from + kUp * s - kFalls * s * s / 2);
                }
                return std::pair{speed * t, kFloor + rise};
            };
            walk(path, solid, body, 4);
        }
    }
    const auto drop = [&](double x) { return (std::clamp(x, 600.0, 2000.0) - 600) * slope; };
    for (const double over : {60.0, 80.0}) {
        const auto ceiling = [&](double x, double z, double h) { return z + h > 60 * kInch + over - drop(x + h); };
        walk([&](double t) { return std::pair{450 * t, 60 * kInch - drop(450 * t)}; }, ceiling, [](double, double) { return false; }, 4);
    }
    CHECK(went > 200 && lowered > 10);
}

// The player's own height by what is straight over the eyes.
void EyesUnderCeilings() {
    const FVector still{0, 0, 0};
    const eyes::Player foot;
    const double half = 3 * kInch, ease = 10;
    const eyes::Trace low = Room(60 / kInch, -1e9), in = [](const Vec3&, const Vec3&, float, eyes::Stops) { return 0.0; };
    const auto open = [](const Vec3&, const Vec3&, float, eyes::Stops) { return 1.0; };
    {
        // Under a ceiling 50 cm over the camera, short of it by the box, the room to ease in and a centimetre.
        eyes::EyePlace place;
        CHECK(std::fabs(place.Up(still, foot, 12, 30, Room(50 / kInch, -1e9), 1000) - (50 - half - ease - 1)) < 0.05);
        // The profile's part asks nothing of the world, and neither does the player's at 0.
        eyes::EyePlace alone;
        CHECK(Is(alone.Up(still, foot, 12, 0, [](const Vec3&, const Vec3&, float, eyes::Stops) { CHECK(!"asked"); return 0.0; }, 1000), 12));
    }
    {
        // One that comes to be in something keeps what it had, and one that starts there has none until it is out.
        eyes::EyePlace place;
        CHECK(Is(place.Up(still, foot, 12, 30, open, 1000), 42) && Is(place.Up(still, foot, 12, 30, in, 1010), 42));
        eyes::EyePlace starts;
        CHECK(Is(starts.Up(still, foot, 12, 30, in, 1000), 12) && Is(starts.Up(still, foot, 12, 30, open, 1010), 12.9));
        // Nearer than the room to ease in and not in it: down at 180 cm/s. In it: at once.
        eyes::EyePlace over;
        over.Up(still, foot, 12, 30, open, 1000);
        CHECK(Is(over.Up(still, foot, 12, 30, Room((42 + half + 5) / kInch, -1e9), 1010), 40.2));
        CHECK(std::fabs(over.Up(still, foot, 12, 30, Room((30 + half + 1) / kInch, -1e9), 1020) - 30) < 0.05);
    }
    {
        // The game's word for a start in something. Told so in the first frame the player has what they set, and later what they had,
        // and a lean is not held by it.
        const eyes::Trace starts = [](const Vec3&, const Vec3&, float, eyes::Stops) { return eyes::kStartsIn; };
        eyes::EyePlace first;
        CHECK(Is(first.Up(still, foot, 12, 30, starts, 1000), 42));
        eyes::EyePlace later;
        const double had = later.Up(still, foot, 12, 30, Room(50 / kInch, -1e9), 1000);
        CHECK(had < 40 && Is(later.Up(still, foot, 12, 30, starts, 1010), had));
        for (const double lean : {5.0, 20.0, 60.0}) CHECK(Is(later.Lean({0, 0, 12}, {lean, 0, 0}, starts, true, 0.9f, 1020).X, lean));
    }
    {
        // In a scene and in a Titan alike.
        for (const eyes::Player& p : {eyes::Player{true}, eyes::Player{false, false, 0, true}}) {
            eyes::EyePlace place;
            CHECK(std::fabs(place.Up(still, p, 12, 30, Room(40 / kInch, -1e9), 1000) - (40 - half - ease - 1)) < 0.05);
        }
    }
    {
        // A lean from the raised eye stops at the ceiling and at a wall, each short by the box, and takes nothing off the rise.
        eyes::EyePlace place;
        const FVector eye{0, 0, 12};
        CHECK(std::fabs(place.Lean(eye, {0, 0, 40}, Room(50 / kInch, -1e9), true, 0.9f, 1000).Z - (50 - half - 12)) < 0.05);
        eyes::EyePlace wall;
        // Source's y is to the left.
        const FVector right{0, -40, 0}, stopped = wall.Lean(eye, right, Room(1e9, 0, 30 / kInch), true, 0.9f, 1000);
        CHECK(std::fabs(std::fabs(stopped.Y) - (30 - half)) < 0.05 && stopped.Z == 0);
        eyes::EyePlace off;
        CHECK(off.Lean(eye, right, Room(1e9, 0, 30 / kInch), false, 0.9f, 1000).Y == -40);
        // One along the ceiling that the rise was stopped by is free to go.
        eyes::EyePlace under;
        const double up = under.Up(still, foot, 12, 30, low, 1000);
        CHECK(std::fabs(under.Lean({0, 0, up}, right, low, true, 0.9f, 1000).Y + 40) < 0.05);
    }
}

// What the game keeps of its player. A handle of -1 is of nothing, and 0 is of something.
void PlayerOfTheGame() {
    const eyes::PlayerFields fields{4, 12, 16, 20};
    std::array<std::uint8_t, 24> at{};
    const auto put = [&](std::size_t where, std::int32_t value) { std::memcpy(at.data() + where, &value, sizeof(value)); };
    put(16, -1);
    const eyes::Player stands = eyes::PlayerAt(at.data(), fields, false);
    CHECK(!stands.titan && !stands.sightsUp && stands.observerMode == 0 && !stands.scripted && !stands.crouched);
    for (const std::int32_t handle : {0, 0x120034}) {
        put(16, handle);
        CHECK(eyes::PlayerAt(at.data(), fields, false).scripted);
    }
    put(16, -1), put(20, 2), put(12, 5), at[4] = 1;
    const eyes::Player other = eyes::PlayerAt(at.data(), fields, true);
    CHECK(other.titan && other.sightsUp && other.observerMode == 5 && !other.scripted && other.crouched);
}

// Someone 3 m off before a wall 30 m off. The solid world has only the wall.
void MarkOnPeople() {
    const eyes::Trace street = [](const Vec3& a, const Vec3& b, float, eyes::Stops on) {
        const double to = (on == eyes::Stops::Bullets ? 300 : 3000) / kInch;
        return b.x - a.x > to ? to / (b.x - a.x) : 1.0;
    };
    const Vec3 at{0, 0, 60};
    const std::optional<double> reach = eyes::ShotStopsAt(street, at, Rot{0, 0, 0});
    CHECK(reach && std::fabs(*reach * kInch - 300) < 1e-6);
    // The mark is seen from eyes 12 cm up where the shot goes into them, not 11 cm over it.
    const auto s = eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), Headset(), std::nullopt, 12, kGoes);
    uht::vr::AimDepth depth;
    const Vec3 from = uht::source::ToNeutral(at);
    const auto marks = uht::headset::AimMarks(s.eyes, {from.x, from.y, from.z}, {1, 0, 0}, 100, *reach * kInch, depth, 1000);
    for (const auto& mark : marks) CHECK(mark.shown && std::fabs(mark.up - -12.0 / 300) < 1e-4);
    // Nothing in reach, and one's own gun.
    CHECK(!eyes::ShotStopsAt([](const Vec3&, const Vec3&, float, eyes::Stops) { return 1.0; }, at, Rot{0, 0, 0}));
    CHECK(!eyes::ShotStopsAt([](const Vec3&, const Vec3&, float, eyes::Stops) { return 0.0005; }, at, Rot{0, 0, 0}));
}

// From a wall 30 m off onto a head 3 m off, seen from eyes 12 cm up. In VR the mark is on it in that frame, and never further out
// than the shot goes.
void MarkAfterFlick() {
    const Vec3 at{0, 0, 60};
    double out = 3000;
    const eyes::Trace world = [&](const Vec3& a, const Vec3& b, float, eyes::Stops) { return out / kInch / (b.x - a.x); };
    eyes::AimReach vr, screen;
    double now = 1000;
    const auto on = [&](eyes::AimReach& reach, bool inside) { return reach.Next(world, at, Rot{0, 0, 0}, inside, now) * kInch; };
    CHECK(std::fabs(on(vr, true) - 3000) < 1e-6 && std::fabs(on(screen, false) - 3000) < 1e-6);
    out = 300, now += 11;
    CHECK(std::fabs(on(vr, true) - 300) < 1e-6);
    now += 60;
    CHECK(std::fabs(on(screen, false) - 300) < 1e-6);
    // And back over an edge: at once in VR, where the mark is eased after this, and eased by what is seen of it on the screen.
    out = 3000, now += 70;
    CHECK(std::fabs(on(vr, true) - 3000) < 1e-6);
    const double eased = on(screen, false);
    CHECK(eased > 300 && eased < 900);
    now += 2000;
    CHECK(std::fabs(on(screen, false) - 3000) < 1e-6);
}

struct Asked {
    int solid = 0, shot = 0;
    std::uint32_t mask = 0;
    const void* leftOut = nullptr;
    bool startsIn = false;
} g_asked;
void __fastcall SolidTrace(const float*, const float*, const float*, const float*, std::uint32_t mask, void* trace) {
    ++g_asked.solid, g_asked.mask = mask;
    const float fraction = g_asked.startsIn ? 1.0f : 0.25f;
    std::memcpy(static_cast<std::uint8_t*>(trace) + 0x2C, &fraction, sizeof(fraction));
    static_cast<std::uint8_t*>(trace)[0x37] = g_asked.startsIn;
}
void __fastcall BulletTrace(const float*, const float*, const float*, const float*, bool, std::uint32_t mask, const void* leaveOut, int, void* trace) {
    ++g_asked.shot, g_asked.mask = mask, g_asked.leftOut = leaveOut;
    const float fraction = 0.5f;
    std::memcpy(static_cast<std::uint8_t*>(trace) + 0x2C, &fraction, sizeof(fraction));
}

// The aim asks the trace a shot is stopped by, for the one who fires, and the eyes the solid world without what only players stop at.
void TracesOfTheGame() {
    uht::respawn::AimTraceFound solid{};
    solid.wrapper = reinterpret_cast<std::uintptr_t>(&SolidTrace), solid.mask = 0x1400B, solid.fraction = 0x2C;
    uht::respawn::ShotTraceFound shot{};
    shot.function = reinterpret_cast<std::uintptr_t>(&BulletTrace), shot.mask = 0x46404033;
    const int me = 0;
    const Vec3 a{0, 0, 0}, b{100, 0, 0};
    g_asked = {};
    CHECK(eyes::TraceBy(solid, shot, &me, a, b, 0, eyes::Stops::Bullets) == 0.5);
    CHECK(g_asked.shot == 1 && g_asked.solid == 0 && g_asked.mask == 0x46404033 && g_asked.leftOut == &me);
    CHECK(eyes::TraceBy(solid, shot, &me, a, b, 3, eyes::Stops::Eyes) == 0.25);
    CHECK(g_asked.shot == 1 && g_asked.solid == 1 && g_asked.mask == 0x40400B);
    CHECK(eyes::TraceBy(solid, std::nullopt, &me, a, b, 0, eyes::Stops::Bullets) == 0.25 && g_asked.solid == 2);
    g_asked.startsIn = true;
    CHECK(eyes::TraceBy(solid, shot, &me, a, b, 3, eyes::Stops::Eyes) == eyes::kStartsIn);
}

// The player the crosshair was drawn for is not asked anything once the game has another, or none, or another level.
void PlayersGone() {
    int one = 0, two = 0;
    eyes::DrawnFor drawn;
    CHECK(!drawn.Now(0, std::nullopt));
    drawn.Set(&one, 7);
    CHECK(drawn.Now(7, &one) == &one && drawn.Now(7, std::nullopt) == &one);
    CHECK(!drawn.Now(7, &two) && !drawn.Now(7, nullptr) && !drawn.Now(8, &one));
    drawn.Clear();
    CHECK(!drawn.Now(7, std::nullopt));
}

uht::vr::View Looking(uht::vr::View v, double pitch) {
    const float half = static_cast<float>(pitch * 3.14159265358979 / 360);
    v.head.turn[0] = std::sin(half), v.head.turn[3] = std::cos(half);
    return v;
}

// Leans against walls, cover, a crate and a post with the head turned every way. The lean is stopped by a box that does not turn, so
// turning alone never moves the eyes, and the near planes' corners are in that box and so not in what it is kept out of.
void LeansAndTheNearPlane() {
    struct Block { Vec3 mins, maxs; };
    constexpr double kFar = 1e4;
    struct Place { std::vector<Block> blocks; double eyeZ; };
    const Block floor{{-kFar, -kFar, -kFar}, {kFar, kFar, 0}};
    const Block left{{-kFar, 16.05, 0}, {kFar, kFar, kFar}}, ahead{{16.05, -kFar, 0}, {kFar, kFar, kFar}};
    const std::vector<Place> places{{{floor, left}, 64.7}, {{floor, left, ahead}, 64.7},
                                    {{floor, {{16.05, -kFar, 0}, {60, kFar, 55}}}, 64.7},   // cover
                                    {{floor, {{16.05, -20, 0}, {60, 20, 28}}}, 38},          // a crate, crouched
                                    {{floor, {{16.05, 14, 0}, {22, 20, kFar}}}, 64.7},      // a post past the shoulder
                                    {{floor, left, {{-kFar, -kFar, 72.05}, {kFar, kFar, kFar}}}, 64.7},  // a ceiling just over the player's box
                                    {{floor, {{-kFar, 8, 72.05}, {kFar, 12, kFar}}}, 64.7},                // a beam to the side of the head
                                    {{floor, {{-kFar, -kFar, 47.05}, {kFar, kFar, kFar}}}, 38}};           // and crouched
    const auto in = [](const Block& b, const Vec3& p, double half) {
        return p.x + half > b.mins.x && p.x - half < b.maxs.x && p.y + half > b.mins.y && p.y - half < b.maxs.y && p.z + half > b.mins.z && p.z - half < b.maxs.z;
    };
    const uht::vr::View v = Headset();
    const std::array lenses{eyes::LensOf(uht::vr::Centred(v.eyes[0].fov)), eyes::LensOf(uht::vr::Centred(v.eyes[1].fov))};
    int stopped = 0, games = 0;
    for (const Place& where : places) {
        const eyes::Trace world = [&](const Vec3& a, const Vec3& b, float half, eyes::Stops) {
            constexpr int kSteps = 800;
            for (int k = 0; k <= kSteps; ++k) {
                const double t = static_cast<double>(k) / kSteps;
                const Vec3 p{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
                for (const Block& one : where.blocks) if (in(one, p, half)) return k ? (k - 1.0) / kSteps : eyes::kStartsIn;
            }
            return 1.0;
        };
        const Vec3 eye = uht::source::ToNeutral(Vec3{0, 0, where.eyeZ});
        const eyes::Clear clear{{eye.x, eye.y, eye.z}, eyes::EyePlace::Over({eye.x, eye.y, eye.z}, world)};
        for (const FVector& way : {FVector{60, 0, 0}, FVector{-60, 0, 0}, FVector{0, -60, 0}, FVector{0, 60, 0}, FVector{45, -45, 0}, FVector{40, 0, -40}, FVector{0, 0, -170}}) for (const double part : {0.0, 0.1, 0.25, 0.5, 1.0}) {
            const FVector lean{way.X * part, way.Y * part, way.Z * part};
            eyes::EyePlace place;
            double now = 1000;
            std::optional<FVector> was;
            for (double pitch = -80; pitch <= 80; pitch += 20) for (double yaw = -180; yaw < 180; yaw += 15) {
                const FVector went = place.Lean({eye.x, eye.y, eye.z}, lean, world, true, 0.9f, now += 11);
                if (was) CHECK(std::hypot(went.X - was->X, went.Y - was->Y, went.Z - was->Z) < 2);
                was = went;
                stopped += std::hypot(went.X - lean.X, went.Y - lean.Y, went.Z - lean.Z) > 1;
                const auto s = eyes::StandIn(eyes::CleanOf({0, 0, where.eyeZ}, Rot{0, yaw, 0}), Looking(v, pitch), std::nullopt, 0, [&](const FVector&, const FVector&) { return went; });
                const auto passes = eyes::PassesIn(s, lenses, clear);
                const double off = std::min(passes[0].nearInches.value_or(100), 7.0);
                CHECK(off >= eyes::kNearestPlane && passes[1].nearInches == passes[0].nearInches);
                games += part == 0 && off == 7;
                for (std::size_t i = 0; i < 2; ++i) for (const double x : {-1.0, 1.0}) for (const double y : {-1.0, 1.0}) {
                    const FVector c = ::cameraunlock::unreal::QuatRotateVec(s.eyes[i].turn, {off, x * off * lenses[i].across, y * off * lenses[i].up});
                    const FVector& e = s.eyes[i].at;
                    const Vec3 corner = uht::source::ToSource(Vec3{e.X + c.X * kInch, e.Y + c.Y * kInch, e.Z + c.Z * kInch});
                    for (const Block& one : where.blocks) CHECK(!in(one, corner, -1e-3));
                }
            }
        }
    }
    CHECK(stopped > 1000);
    // With no lean and nothing low overhead the game's own 7 inches are kept, whichever way the head turns.
    CHECK(games >= 5 * 9 * 24);
    {
        const auto at = [&](double lean, double over) {
            const auto s = eyes::StandIn(eyes::CleanOf({0, 0, 64}, Rot{0, 0, 0}), v, std::nullopt, 0, [&](const FVector&, const FVector&) { return FVector{lean * kInch, 0, 0}; });
            const Vec3 still = uht::source::ToNeutral(Vec3{0, 0, 64});
            return *eyes::PassesIn(s, lenses, {{still.x, still.y, still.z}, over})[0].nearInches;
        };
        // It comes in evenly as the lean grows, and stays in out of the player's box. A low ceiling brings it in with no lean.
        for (double lean = 0; lean < 30; lean += 0.25) CHECK(at(lean + 0.25, 16) <= at(lean, 16) && at(lean, 16) - at(lean + 0.25, 16) < 0.3);
        CHECK(at(0, 16) > 7 && at(8, 16) < 7 && at(8, 16) > 3 && at(30, 16) < 1.5);
        CHECK(at(0, 7) < 7 && at(0, 7) > 4);
        // A headset that sees very wide is not given less than leaves depth for what is far.
        const auto s = eyes::StandIn(eyes::CleanOf({0, 0, 64}, Rot{0, 0, 0}), v, std::nullopt, 0, [](const FVector&, const FVector&) { return FVector{100, 0, 0}; });
        CHECK(eyes::PassesIn(s, {eyes::Lens{4, 4}, eyes::Lens{4, 4}}, {{0, 0, 0}, 16})[0].nearInches == eyes::kNearestPlane);
        const eyes::Trace starts = [](const Vec3&, const Vec3&, float, eyes::Stops) { return eyes::kStartsIn; };
        CHECK(Is(eyes::EyePlace::Over({0, 0, 0}, starts), 3));
    }
    // The eye that sees widest says how near, whichever of the two it is.
    const auto s = eyes::StandIn(eyes::CleanOf({0, 0, 64}, Rot{0, 0, 0}), v, std::nullopt, 0, kGoes);
    const eyes::Lens narrow{1, 1}, wide{2, 1};
    const double wideLeft = eyes::NearWithin(s, {wide, narrow}, 3), wideRight = eyes::NearWithin(s, {narrow, wide}, 3);
    CHECK(Is(wideLeft, wideRight) && wideLeft < eyes::NearWithin(s, {narrow, narrow}, 3) - 0.1);
}

// Source has x ahead, y to the left and z up, in inches, and a pitch that looks down.
void EyesInTheWorld() {
    const Vec3 at{100, 200, 50};
    const eyes::Lens lens = eyes::LensOf(uht::vr::Centred(Headset().eyes[0].fov));
    CHECK(std::fabs(lens.across - std::tan(0.9)) < 1e-6 && std::fabs(lens.up - std::tan(0.85)) < 1e-6);
    {
        // The camera looks 30 degrees down, and the player sits level.
        const auto s = eyes::StandIn(eyes::CleanOf(at, Rot{30, 0, 0}), Headset(), std::nullopt, 0, kGoes);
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
        const auto s = eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt, 0, kGoes);
        const auto left = eyes::PassAt(s.eyes[0], lens);
        CHECK(Near(left.origin, 100 - kHalfEyeCm / kInch, 200 - 25 / kInch, 50 + 10 / kInch));
        CHECK(std::fabs(left.angles.yaw - 90) < 1e-3);
    }
    {
        // Looking 40 degrees up, and then with the head tipped 15 degrees onto the left shoulder.
        const float up = 20 * 3.14159265f / 180, tip = 7.5f * 3.14159265f / 180;
        uht::vr::View v = Headset();
        v.head.turn[0] = std::sin(up), v.head.turn[3] = std::cos(up);
        const auto looksUp = eyes::PassAt(eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt, 0, kGoes).eyes[0], lens);
        CHECK(std::fabs(looksUp.angles.pitch + 40) < 1e-3 && std::fabs(looksUp.angles.roll) < 1e-3);
        v = Headset();
        v.head.turn[2] = std::sin(tip), v.head.turn[3] = std::cos(tip);
        const auto tipped = eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt, 0, kGoes);
        const auto left = eyes::PassAt(tipped.eyes[0], lens), right = eyes::PassAt(tipped.eyes[1], lens);
        // Source rolls to the right for more than zero. The left eye is the lower one.
        CHECK(std::fabs(left.angles.roll + 15) < 1e-3 && std::fabs(left.angles.pitch) < 1e-3);
        CHECK(left.origin.z < right.origin.z - 0.5);
    }
    {
        // 12 cm over a camera that looks 30 degrees down; a lean starts from there, and the player's own setting is not in it twice.
        uht::vr::View v = Headset();
        const auto middle = [&](double up, auto&& stop) {
            const auto s = eyes::StandIn(eyes::CleanOf(at, Rot{30, 0, 0}), v, std::nullopt, up, stop);
            return uht::source::ToSource(Vec3{s.head.at.X, s.head.at.Y, s.head.at.Z});
        };
        CHECK(Near(middle(12, kGoes), 100, 200, 50 + 12 / kInch));
        v.head.at[0] = 0.25f, v.head.at[1] = 0.2f, v.raise = 0.2f;
        CHECK(Near(middle(32, kGoes), 100, 200 - 25 / kInch, 50 + 32 / kInch));
        // A wall takes the lean and leaves the height.
        CHECK(Near(middle(32, [](const FVector& from, const FVector&) { return FVector{0, 0, from.Z > 0 ? 0.0 : 9.0}; }), 100, 200, 50 + 32 / kInch));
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
        return eyes::Seen(point, eyes::PanelOf(eyes::StandIn(eyes::CleanOf(at, Rot{0, 0, 0}), v, std::nullopt, v.raise * 100, kGoes), v, 16.0 / 9));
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
            CHECK(r.tanFov == 0xD4 && r.nearPlane == 0xFC);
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
            CHECK(rva(client, y.nearPlane) == 0x359EC0);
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
        const ShotTraceFound shot = FindShotTrace(client, t);
        // Source's bits for people and hitboxes, which the solid world's mask has not.
        CHECK((shot.mask & 0x42000000) == 0x42000000 && (t.mask & 0x42000000) == 0);
        if (pinned) CHECK(rva(client, shot.function) == 0x15E360 && shot.mask == 0x46404033);
        const Va player = FindViewPlayer(client);
        if (pinned) CHECK(rva(client, player) == 0x14EF40);
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("client.dll: %s\n", e.what());
    }
    try {
        const std::uint32_t zooming = FindNetvar(client, "m_bZooming");
        if (pinned) CHECK(zooming == 0x1698);
        const std::uint32_t disabled = FindNetvar(client, "m_weaponDisabled"), duck = FindNetvar(client, "m_duckState"), observer = FindNetvar(client, "m_iObserverMode");
        const std::uint32_t scene = FindNetvar(client, "m_animViewEntity");
        if (pinned) CHECK(scene == 0x2680 && duck == 0x245C);
        if (pinned) CHECK(disabled == 0x15A5 && observer == 0x2ABC);
        const std::uint32_t titan = FindIsTitan(client);
        if (pinned) CHECK(titan == 0x4B0);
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
    CHECK((p.vr.eyeUpM == 0.12));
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
    uht::test::Run("EyesRise", [] { EyesRise(); });
    uht::test::Run("EyesUnderCeilings", [] { EyesUnderCeilings(); });
    uht::test::Run("EyesPastLowThings", [] { EyesPastLowThings(); });
    uht::test::Run("LeansAndTheNearPlane", [] { LeansAndTheNearPlane(); });
    uht::test::Run("PlayerOfTheGame", [] { PlayerOfTheGame(); });
    uht::test::Run("MarkOnPeople", [] { MarkOnPeople(); });
    uht::test::Run("MarkAfterFlick", [] { MarkAfterFlick(); });
    uht::test::Run("TracesOfTheGame", [] { TracesOfTheGame(); });
    uht::test::Run("PlayersGone", [] { PlayersGone(); });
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
