// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// What one RenderView of the game becomes, with a stand-in for the game and for what has the two pictures. Each draw is
// kept with what the game would have read from the view it is handed.

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "check.h"
#include "two_eyes.h"
#include "two_eyes_rig.h"

using namespace uht;
using namespace uht::source;
using test::Near;
using namespace uht::source::rig;

namespace {

constexpr double kDegree = 3.14159265358979323846 / 180;

// How far along the right of `a` the view of `b` stands from it.
double Aside(const Drawn& a, const Drawn& b) {
    const Vec3 r = RightOf(a.view.angles);
    return (b.view.origin.x - a.view.origin.x) * r.x + (b.view.origin.y - a.view.origin.y) * r.y + (b.view.origin.z - a.view.origin.z) * r.z;
}

void TestFlat() {
    std::printf("-- a frame with 3D and VR off\n");
    Rig r;
    const auto flat = [&](const std::vector<Drawn>& d, int what = 3) {
        return d.size() == 1 && d[0].what == what && !d[0].cut && !d[0].twice && Near(d[0].view.angles.yaw, 5, 1e-4) && r.screen.said.empty();
    };
    CHECK(flat(r.Next()));
    r.eyes.Show(nullptr);
    CHECK(flat(r.Next()));
    r.eyes.Show(&r.screen);
    // With 3D on: a picture within the picture, another size than the screen, a second player and a view before the fields are known.
    r.screen.deep = true;
    CHECK(flat(r.Next(View(), 1), 1));
    CHECK(flat(r.Next(View(800, 600))));
    r.game.alone = false;
    CHECK(flat(r.Next()));
    r.game.alone = true, r.game.slot = 1;
    CHECK(flat(r.Next()));
    r.game.slot = 0, r.game.found = false;
    const std::vector<Drawn> unknown = r.Next();
    CHECK(unknown.size() == 1 && Near(unknown[0].view.angles.yaw, 30, 1e-4));
    r.game.found = true;
    CHECK(r.Next().size() == 2);
}

void TestDeep() {
    std::printf("-- a frame in 3D\n");
    Rig r;
    r.screen.deep = true;
    const std::vector<Drawn> d = r.Next();
    CHECK(d.size() == 2);
    if (d.size() != 2) return;
    // The left eye has no HUD, and the right one has it and draws no monitor again. Both look the way the head is turned.
    CHECK(d[0].what == 1 && d[1].what == (3 | kNoMonitors));
    CHECK(d[0].twice && d[1].twice && !d[0].cut && !d[1].cut && !r.eyes.Twice());
    CHECK(Near(d[0].view.angles.yaw, 5, 1e-4) && Near(d[1].view.angles.yaw, 5, 1e-4) && Near(d[0].view.angles.pitch, d[1].view.angles.pitch, 1e-4));
    CHECK(Near(Aside(d[0], d[1]), 2 * 0.02 * 100, 1e-3));
    CHECK(r.screen.said.size() == 4 && r.screen.said[0].starts_with("aim ") && r.screen.said[1] == "left" && r.screen.said[2] == "right of 2" && r.screen.said[3] == "done");
    CHECK(!r.eyes.Eye());
    // The held weapon's own pass goes with the eye, by as much less as its lens is narrower.
    std::optional<EyeDrawn> left, right;
    r.drawn.clear();
    r.meanwhile = [&](int n) { (n == 1 ? left : right) = r.eyes.Eye(); };
    r.Frame();
    const double apart = 2 * 0.02 * 100;
    CHECK(!left && right && !right->inside);
    if (right) {
        const Drawn eye{0, {0, r.game.players[0].last->posedOrigin, r.game.players[0].last->posedAngles, 0}}, weapon{0, {0, right->weapon, right->angles, 0}};
        CHECK(Near(Aside(eye, weapon), WeaponSeparation(apart, 90, 54), 1e-3));
    }
}

void TestInside() {
    std::printf("-- a frame for the lenses of a headset\n");
    Rig r;
    r.screen.headset = true;
    const std::vector<Drawn> d = r.Next();
    CHECK(d.size() == 2 && r.game.stood == 1);
    if (d.size() != 2) return;
    CHECK(d[0].what == 1 && d[1].what == (3 | kNoMonitors) && d[0].twice && d[1].twice);
    CHECK((r.screen.said == std::vector<std::string>{"inside 1600x900", "begins", "left", "right of 3 inside", "done"}));
    // One field of view for both, as wide as the further side of either lens, and each lens's part of it.
    CHECK(d[0].cut && d[1].cut && Near(std::tan(d[0].view.fov * kDegree / 2), 1.4, 1e-4) && d[0].view.fov == d[1].view.fov);
    CHECK(Near(d[0].left, 0, 1e-5) && Near(d[0].right, 0.5 + 0.9 / 2.8, 1e-5) && Near(d[1].left, 0.5 - 0.9 / 2.8, 1e-5) && Near(d[1].right, 1, 1e-5));
    CHECK(Near(Aside(d[0], d[1]), 6.4 / kInchToCm, 1e-3));
    CHECK(r.game.players[0].last && r.game.players[0].last->inside);
    // The clean aim is the game's own, whichever way the head looks.
    CHECK(Near(r.game.players[0].last->cleanAngles.yaw, 30, 1e-4));
    // Out of play it is one flat frame, with nothing of 3D.
    r.game.plays = false, r.screen.deep = true;
    CHECK(r.Next().size() == 1 && !r.drawn[0].cut && r.screen.said.empty());
}

void TestRaised() {
    std::printf("-- a player who has their eyes set higher, under a low ceiling\n");
    Rig r;
    r.screen.headset = true;
    const auto middle = [&] {
        const std::vector<Drawn> d = r.Next();
        const Vec3 a = d.at(0).view.origin, b = d.at(1).view.origin;
        return Vec3{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
    };
    const Vec3 level = middle(), from = r.game.leansFrom;
    r.screen.lenses.head.at[0] = 0.2f;
    const Vec3 leaned = middle();
    r.screen.lenses.head.at[1] = r.screen.lenses.raise = 0.3f;
    CHECK(Near(middle().z - level.z, 30 / kInchToCm, 1e-3));
    r.game.rises = 0.1;
    const Vec3 low = middle();
    CHECK(Near(low.z - level.z, 3 / kInchToCm, 1e-3) && Near(low.x, leaned.x, 1e-3) && Near(low.y, leaned.y, 1e-3));
    CHECK(Near(r.game.leansFrom.z - from.z, 3, 1e-3));
}

void TestReticle() {
    const double tip = 30 * std::acos(-1.0) / 180;
    // The game's own camera rolled as well, as after a portal in the floor.
    for (const float roll : {0.0f, 40.0f}) {
        Rig r;
        r.screen.headset = true;
        r.screen.lenses.head.turn[2] = static_cast<float>(-std::sin(tip / 2)), r.screen.lenses.head.turn[3] = static_cast<float>(std::cos(tip / 2));
        const auto half = [&](double aimed) {
            r.game.aimed = aimed;
            Setup view = View();
            SourceView clean = ReadView(view.data(), kView);
            clean.angles.pitch = 0, clean.angles.roll = roll;
            WriteView(view.data(), kView, clean.origin, clean.angles);
            r.Next(std::move(view));
            const vr::Mark::Reticle& at = r.screen.marks[0].reticle;
            CHECK(r.screen.marks[0].shown && r.screen.marks[1].shown && at.shown && r.screen.marks[1].reticle.shown);
            // To an eye whose head is tipped to the right the world is tipped to the left.
            const double wide = std::hypot(at.right[0], at.right[1], at.right[2]);
            CHECK(std::abs(at.right[0] / wide - std::cos(tip)) < 1e-3 && std::abs(at.right[1] / wide - std::sin(tip)) < 1e-3);
            CHECK(std::abs(at.up[0] / wide + std::sin(tip)) < 1e-3 && std::abs(at.up[1] / wide - std::cos(tip)) < 1e-3);
            return wide / -at.middle[2];
        };
        const double close = half(120), distant = half(360);
        CHECK(std::abs(close / distant - 3) < 0.02);
    }
}

void TestScope() {
    std::printf("-- a scope in a headset\n");
    Rig r;
    r.screen.headset = true;
    const std::vector<Drawn> hip = r.Next();
    r.game.times = 3;
    r.screen.lenses.head.turn[1] = std::sin(12.5f * 3.14159265f / 180), r.screen.lenses.head.turn[3] = std::cos(12.5f * 3.14159265f / 180);
    const std::vector<Drawn> d = r.Next(View(1600, 900, 30));
    CHECK(d.size() == 3 && r.game.hip == 30);
    if (d.size() != 3) return;
    CHECK((r.screen.said == std::vector<std::string>{"inside 1600x900", "scope begins", "scope", "begins", "left", "right of 3 inside", "done"}));
    // Square, along the clean aim from the clean eye though the head is turned, with no weapon and no HUD.
    CHECK(d[0].what == kNoMonitors && d[0].twice && !d[0].cut && d[0].aspect == 1);
    CHECK(Near(d[0].view.fov, 2 * std::atan(std::tan(15 * kDegree) / 3) / kDegree, 1e-4));
    CHECK(Near(d[0].view.origin.x, 100, 1e-3) && Near(d[0].view.origin.y, 200, 1e-3) && Near(d[0].view.angles.yaw, 30, 1e-3) && Near(d[0].view.angles.pitch, 10, 1e-3));
    // The eyes are as wide as at the hip, and the left one draws the monitors all the same.
    CHECK(d[1].what == 1 && d[2].what == (3 | kNoMonitors) && d[1].cut && d[2].cut && d[1].view.fov == hip[0].view.fov && d[1].aspect == hip[0].aspect);
    CHECK(std::fabs(d[1].view.angles.yaw - hip[0].view.angles.yaw) > 20);
    CHECK(r.screen.glass && (*r.screen.glass)[0].shown && (*r.screen.glass)[1].shown && (*r.screen.glass)[0].cross);
    // The way to the middle of the glass is off to the side of the turned head, a metre from it.
    if (r.screen.glass) {
        const vr::Vec& m = (*r.screen.glass)[0].middle;
        CHECK(std::fabs(m[0]) > 0.3f && Near(std::hypot(m[0], m[1], m[2]), 1, 0.05));
    }
    // One that takes the game under the headset's rate is not drawn, and nor is one with the scope down.
    r.screen.keeps = false;
    CHECK(r.Next(View(1600, 900, 30)).size() == 2 && !r.screen.glass);
    r.screen.keeps = true, r.game.times = 1;
    CHECK(r.Next().size() == 2 && !r.screen.glass);
    // In 3D without a headset the whole view is zoomed, as the game has it.
    r.screen.headset = false, r.screen.deep = true, r.game.times = 3;
    const std::vector<Drawn> deep = r.Next(View(1600, 900, 30));
    CHECK(deep.size() == 2 && deep[0].view.fov == 30);
    // A camera's glass has no cross.
    TwoEyes camera{r.game, {2000, 100, false}};
    camera.Show(&r.screen);
    r.screen.headset = true;
    Setup view = View(1600, 900, 30);
    camera.DrawFrame(view.data(), 3, [](std::uint8_t*, int) {});
    CHECK(r.screen.glass && !(*r.screen.glass)[0].cross);
}

// A game that draws a scope over the whole picture does it in none of the headset's, and has its flag back after each frame.
void TestOwnScope() {
    std::printf("-- a scope of the game's own over the picture\n");
    Rig r;
    std::vector<int> flags;
    r.meanwhile = [&](int) { flags.push_back(r.game.ownScope); };
    r.game.times = 3, r.game.ownScope = 5;
    r.screen.headset = true;
    const std::vector<Drawn> up = r.Next(View(1600, 900, 30));
    CHECK(up.size() == 3 && flags == std::vector<int>({0, 0, 0}) && r.game.ownScope == 5 && r.game.sawOwnScope);
    if (up.size() == 3) CHECK(up[0].what == kNoMonitors && up[1].what == 0 && up[2].what == (kDrawHud | kNoMonitors));
    // Without the glass the player keeps the game's scope and weapon: one that is turned off, and a view that still narrows.
    for (const bool keeps : {false, true}) {
        flags.clear(), r.screen.keeps = keeps, r.game.times = keeps ? 1 : 3;
        CHECK(r.Next().size() == 2 && r.drawn[0].what == kDrawWeapon && flags == std::vector<int>({5, 5}) && r.game.ownScope == 5);
    }
    // The scope down, or another weapon in hand.
    r.game.ownScope = 0;
    CHECK(r.Next().size() == 2 && r.drawn[0].what == kDrawWeapon && r.game.ownScope == 0);
    // Out of play, in 3D and flat the game draws its scope as ever.
    r.game.ownScope = 1;
    flags.clear(), r.game.plays = false;
    CHECK(r.Next().size() == 1 && r.drawn[0].what == 3 && flags == std::vector<int>({1}));
    flags.clear(), r.game.plays = true, r.screen.headset = false, r.screen.deep = true;
    CHECK(r.Next().size() == 2 && (r.drawn[0].what & kDrawWeapon) && flags == std::vector<int>({1, 1}));
    flags.clear(), r.screen.deep = false;
    CHECK(r.Next().size() == 1 && r.drawn[0].what == 3 && flags == std::vector<int>({1}) && r.game.ownScope == 1);
}

// The detour of RenderView as it was before 3D, which a player who has neither on has to go on getting.
void AsBefore(Playing& game, std::uint8_t* setup, int what, const TwoEyes::Draw& draw) {
    SavedView saved;
    const bool applied = game.Pose(setup, saved);
    draw(setup, what);
    if (applied) std::memcpy(setup + kView.fov, saved.data(), saved.size());
    if (PlayerView* const view = game.ViewOf(game.Slot())) view->carried = false;
}

void TestOffAsBefore() {
    std::printf("-- with 3D and VR off, everything is as it was before there was either\n");
    struct Seen {
        std::vector<Setup> views;
        std::vector<int> whats;
        std::vector<std::array<double, 5>> left;  // of each player, after each step
        bool operator==(const Seen&) const = default;
    };
    // A tree of frames: some have cameras drawn in them, for another player, before the fields are known, or with the view
    // model carried.
    const auto play = [](unsigned seed, int mode) {
        Rig r;
        r.game.widens = 7;
        if (mode == 1) r.eyes.Show(nullptr);
        Seen seen;
        const auto next = [&seed](unsigned n) { return (seed = seed * 1664525 + 1013904223) / 65536 % n; };
        const auto keep = [&] {
            for (const PlayerView& p : r.game.players)
                seen.left.push_back({p.carried ? 1.0 : 0.0, p.last ? p.last->serial : -1.0, p.last ? p.last->fov : -1.0, p.last ? p.last->posedAngles.yaw : -1.0, p.last ? p.last->cleanOrigin.x : -1.0});
        };
        const std::function<void(int)> frame = [&](int depth) {
            r.game.slot = static_cast<int>(next(3)), r.game.alone = next(2) == 0;
            if (r.game.slot < 2) r.game.found = next(5) != 0;
            else r.game.found = false;  // a slot nobody has
            Setup view = View(next(3) ? 1600 : 512, 900, 40.0f + static_cast<float>(next(60)));
            WriteView(view.data(), kView, {static_cast<double>(next(500)), 200, 64}, {10, static_cast<double>(next(90)), 0});
            const TwoEyes::Draw draw = [&](std::uint8_t* setup, int what) {
                seen.views.emplace_back(setup, setup + view.size()), seen.whats.push_back(what);
                for (unsigned k = next(3); k && depth < 3; --k) {
                    const int slot = r.game.slot;
                    const bool found = r.game.found;
                    if (PlayerView* const p = r.game.ViewOf(slot)) p->carried = next(2) == 0;
                    frame(depth + 1);
                    r.game.slot = slot, r.game.found = found;
                    keep();
                }
            };
            const int what = static_cast<int>(next(8));
            if (mode == 0) AsBefore(r.game, view.data(), what, draw);
            else r.eyes.DrawFrame(view.data(), what, draw);
            seen.views.push_back(view);
            keep();
        };
        for (int i = 0; i < 6; ++i) frame(0);
        CHECK(!r.eyes.Eye() && !r.eyes.Twice() && r.screen.said.empty());
        return seen;
    };
    std::size_t nested = 0;
    for (unsigned seed = 1; seed <= 300; ++seed) {
        const Seen before = play(seed, 0);
        CHECK(before == play(seed, 1) && before == play(seed, 2));
        nested += before.whats.size() - 6;
    }
    CHECK(nested > 1000);
    // Whatever the registers hold, an argument that is not changed is handed on.
    for (const bool three : {false, true}) {
        const DrawArguments given{static_cast<std::uintptr_t>(0x1122334455667788ull), static_cast<std::uintptr_t>(0x99AABBCC00000003ull), static_cast<std::uintptr_t>(0xDDEEFF0000000007ull), three};
        const DrawArguments a = given.With(given.What());
        CHECK(a.second == given.second && static_cast<int>(a.third) == static_cast<int>(given.third) && static_cast<int>(a.fourth) == static_cast<int>(given.fourth));
    }
}

// f22f395d: a camera the game draws in the middle of the right eye's view took that eye for its own, and left its own frame
// behind for the player's.
void TestNested() {
    std::printf("-- a camera drawn in the middle of a frame\n");
    for (const bool inside : {false, true}) {
        Rig r;
        (inside ? r.screen.headset : r.screen.deep) = true;
        std::optional<EyeDrawn> before, during, after;
        std::optional<FrameViews> mine;
        std::vector<int> whats;
        r.meanwhile = [&](int n) {
            if (n != 2) return;
            before = r.eyes.Eye(), mine = r.game.players[0].last, r.game.players[0].carried = true;
            Setup camera = View(1600, 900, 40);
            const Setup had = camera;
            // It asks for the HUD as well, as a script can.
            r.eyes.DrawFrame(camera.data(), 3, [&](std::uint8_t* setup, int what) {
                during = r.eyes.Eye();
                whats.push_back(what);
                CHECK(!IsCut(setup, r.screen.eye) && Near(ReadView(setup, kView).fov, 40));
            });
            CHECK(camera == had);
            after = r.eyes.Eye();
            CHECK(r.game.players[0].last && r.game.players[0].last->serial == mine->serial && r.game.players[0].carried);
        };
        CHECK(r.Next().size() == 2);
        CHECK((whats == std::vector<int>{3}));
        CHECK(before && before->inside == inside && !during && after && after->origin.x == before->origin.x && after->inside == inside);
        CHECK(!r.game.players[0].carried);
        r.meanwhile = nullptr;
        CHECK(r.Next().size() == 2);
    }
}

// A stack of its own. What runs on it can be left for good in the middle, with nothing in it destroyed.
struct Apart {
    std::function<void()> body;
    void* back = nullptr;
    void* fiber = nullptr;
    Va at = 0;

    explicit Apart(void* from) : back(from), fiber(CreateFiber(0x20000, &Start, this)) {
        SwitchToFiber(fiber);  // as far as its address
    }
    ~Apart() { DeleteFiber(fiber); }
    Apart(const Apart&) = delete;
    Apart& operator=(const Apart&) = delete;
    void Run(std::function<void()> f) {
        body = std::move(f);
        SwitchToFiber(fiber);
    }
    void Leave() const { SwitchToFiber(back); }

private:
    static void WINAPI Start(void* self) {
        auto* const a = static_cast<Apart*>(self);
        int here = 0;
        a->at = reinterpret_cast<Va>(&here);
        for (;;) {
            a->Leave();
            a->body();
        }
    }
};

// The engine jumps out of a frame, and in the 32-bit builds no destructor runs.
void TestAbandoned() {
    std::printf("-- a frame the engine jumps out of\n");
    void* const here = ConvertThreadToFiber(nullptr);
    for (const bool menus : {false, true}) {
        Rig r;
        Apart a(here), b(here);
        // The game draws its next frame from no lower than the last one. Where it does, its menus have been drawn since.
        Apart& first = (a.at < b.at) != menus ? a : b;
        Apart& next = &first == &a ? b : a;
        r.screen.deep = true;
        r.meanwhile = [&](int n) {
            if (n == 2) first.Leave();
        };
        first.Run([&] { r.Frame(); });
        CHECK(r.drawn.size() == 2 && r.eyes.Twice() && r.eyes.Eye());
        r.meanwhile = nullptr;
        if (menus) {
            r.eyes.Abandon();
            CHECK(!r.eyes.Twice() && !r.eyes.Eye());
        }
        next.Run([&] { r.Next(); });
        CHECK(r.drawn.size() == 2 && !r.eyes.Twice() && !r.eyes.Eye());
        // The clean view of the frame after is its own, and not the one that was left.
        const unsigned serial = r.game.players[0].last->serial;
        next.Run([&] { r.Next(); });
        CHECK(r.game.players[0].last->serial > serial);
    }
    ConvertFiberToThread();
}

// The engine jumps out of the listing of the world, and pushes and pops views of its own after that.
void TestLeftOnTheStack() {
    std::printf("-- a view that the engine left on its stack\n");
    void* const here = ConvertThreadToFiber(nullptr);
    for (const bool menus : {false, true}) {
        Rig r;
        r.screen.headset = true;
        Apart a(here), b(here);
        Apart &first = (a.at < b.at) != menus ? a : b, &next = &first == &a ? b : a;
        std::vector<Setup> stack{View(), View()};
        stack.reserve(8);
        PutPart(stack.back().data(), r.screen.eye, {}, 1.2f);
        const TwoEyes::ViewStack views{[&] { return stack.back().data(); }, 0x100, [&](const std::uint8_t* v) { stack.emplace_back(v, v + 0x100); }, [&] { stack.pop_back(); }};
        r.meanwhile = [&](int) { r.eyes.ListWorld(views, [&] { first.Leave(); }); };
        first.Run([&] { r.Frame(); });
        CHECK(stack.size() == 3);
        r.meanwhile = nullptr;
        // Not while one of the engine's own is above it.
        stack.push_back(View());
        r.eyes.Abandon();
        CHECK(stack.size() == 4);
        stack.pop_back();
        if (menus) r.eyes.Abandon();
        else next.Run([&] { r.Next(); });
        CHECK(stack.size() == 2);
        r.eyes.Abandon();
        next.Run([&] { r.Next(); });
        CHECK(stack.size() == 2);
    }
    ConvertFiberToThread();
}

void TestUnfit() {
    std::printf("-- a view whose fields are not where they were found\n");
    {
        Rig r;
        r.screen.deep = true, r.screen.eye.fov = 0x3C;
        CHECK(r.Next().size() == 1 && r.screen.refused.find("0x3c") != std::string::npos && r.screen.refused.find("0x38") != std::string::npos);
    }
    const auto shaped = [](float aspect, int width = 1600, int height = 900) {
        Setup s = View(width, height);
        Put(s.data(), 0x6C, aspect);
        return s;
    };
    {
        // A script's picture of any shape turns nothing off, and one of another size than the screen is not judged by.
        Rig r;
        r.screen.deep = true;
        for (int i = 0; i < 10; ++i) CHECK(r.Next(shaped(90)).size() == 1);
        for (int i = 0; i < 100; ++i) r.Next(shaped(90, 512, 512));
        CHECK(r.screen.refused.empty() && r.Next().size() == 2);
        // Once one has fitted, none is judged by.
        for (int i = 0; i < 100; ++i) r.Next(shaped(90));
        CHECK(r.screen.refused.empty());
    }
    {
        Rig r;
        r.screen.headset = true;
        for (int i = 0; i < 100; ++i) CHECK(r.Next(shaped(90)).size() == 1);
        CHECK(r.screen.refused.find("1600 x 900") != std::string::npos);
    }
}

// 06e997e1: 64-bit Garry's Mod's RenderView takes the view, the clear flags and what to draw, and its count of arguments was
// read as one more, so what to draw was taken from a register the game leaves anything in.
void TestDrawArguments() {
    std::printf("-- which argument of an x64 RenderView says what to draw\n");
    const DrawArguments three{7, 3, 0xDEAD, true}, four{0x1000, 7, 3, false};
    CHECK(three.What() == 3 && four.What() == 3);
    const DrawArguments a = three.With(1), b = four.With(3 | kNoMonitors);
    CHECK(a.second == 7 && a.third == 1 && a.fourth == 0xDEAD && a.What() == 1);
    CHECK(b.second == 0x1000 && b.third == 7 && b.fourth == 7 && b.What() == 7);
}

void TestPushed() {
    std::printf("-- the views RenderView hands the renderer\n");
    Rig r;
    r.screen.headset = true;
    int seen = 0;
    r.meanwhile = [&](int) {
        const EyeDrawn eye = *r.eyes.Eye();
        const auto pushed = [&](const Vec3& at, const Rot& angles, float fov, float aspect, const std::function<void(const std::uint8_t*)>& check) {
            Setup v = View(1600, 900, fov);
            WriteView(v.data(), kView, at, angles);
            PutPart(v.data(), r.screen.eye, {}, aspect);
            const Setup had = v;
            {
                const PushedForLens lens(r.eyes, v.data());
                check(v.data());
            }
            CHECK(v == had);
            ++seen;
        };
        pushed(eye.origin, eye.angles, eye.fov, 1.77f, [&](const std::uint8_t* v) {
            CHECK(IsCut(v, r.screen.eye) && At<float>(v, 0x6C) == eye.aspect && At<float>(v, 0x7C) == eye.part.left && At<float>(v, 0x74) == eye.part.top);
        });
        const Vec3 under{eye.origin.x, eye.origin.y, -eye.origin.z};
        pushed(under, {-eye.angles.pitch, eye.angles.yaw, -eye.angles.roll}, eye.fov, 1.77f,
               [&](const std::uint8_t* v) { CHECK(Near(At<float>(v, 0x74), 1 - eye.part.bottom, 1e-6)); });
        pushed({1, 2, 3}, {0, 0, 0}, 40, 1, [&](const std::uint8_t* v) { CHECK(!IsCut(v, r.screen.eye)); });
        // One that is not cut is as it was.
        Setup whole = View();
        const Setup had = whole;
        const PushedForLens lens(r.eyes, whole.data());
        CHECK(whole == had);
    };
    r.Frame();
    CHECK(seen == 6);
    Setup v = View();
    PutPart(v.data(), r.screen.eye, {}, 1);
    const Setup had = v;
    const PushedForLens lens(r.eyes, v.data());
    CHECK(v == had);
}

void TestWorldList() {
    std::printf("-- what the world draws is listed by a lens's whole view\n");
    Rig r;
    std::vector<std::string> did;
    bool cut = true;
    const auto list = [&](const std::uint8_t* top) {
        did.clear();
        r.eyes.ListWorld(
            {[top] { return top; }, 0x100,
            [&, top](const std::uint8_t* whole) {
                did.push_back("push");
                cut = IsCut(whole, r.screen.eye);
                const SourceView is = ReadView(whole, kView), was = ReadView(top, kView);
                CHECK(is.fov == was.fov && is.origin.x == was.origin.x && is.angles.yaw == was.angles.yaw && At<float>(whole, 0x6C) == At<float>(top, 0x6C));
            },
            [&] { did.push_back("pop"); }}, [&] { did.push_back("build"); });
        return did;
    };
    const std::vector<std::string> asItWas{"build"}, whole{"push", "build", "pop"};
    Setup lens = View(), flat = View();
    PutPart(lens.data(), r.screen.eye, {}, 1.2f);
    const Setup had = lens;
    CHECK(list(lens.data()) == asItWas);
    r.screen.deep = true;
    r.meanwhile = [&](int) { CHECK(list(flat.data()) == asItWas); };
    r.Frame();
    r.screen.headset = true;
    r.meanwhile = [&](int) {
        CHECK(list(lens.data()) == whole && !cut && lens == had);
        CHECK(list(flat.data()) == asItWas);
        // From a thread that works for the game while the frame is drawn.
        std::thread([&] { CHECK(list(lens.data()) == asItWas); }).join();
    };
    r.Frame();
    CHECK(list(lens.data()) == asItWas);
}

// r_portalsopenall is one of the engine's cheats, and Left 4 Dead 2's co-op servers are VAC secured. HeadStart writes no
// setting of a game's, whosever session it is, so it has no way of finding one.
// Every way the backend's source has to write in the game's memory by an address: a setting of the game's could be written
// through any of them, whatever it is called. A new one is put here by who has looked at what it writes.
void TestNoSettings() {
    std::printf("-- no setting of the game's is written\n");
    const std::multiset<std::string> known{
        "entities.cpp static_cast<std::uint8_t*>(entity",         // an entity, read
        "flashlight.cpp reinterpret_cast<float*>(state",          // the light's own state
        "view_hook.cpp reinterpret_cast<std::uint8_t*>(all[K]",   // a view RenderView made
        // A material asked for its picture: IMaterial::FindVar, which knows none of the game's settings.
        "missing_texture.cpp FindVar",
        "missing_texture.cpp FindVar",
        "missing_texture.cpp FindVar",
    };
    const std::regex comment(R"(//[^\n]*)");
    const std::regex way(R"((?:reinterpret_cast|static_cast|const_cast|bit_cast)<\s*(?!const\b|void\b)[\w:]+(?:<[^<>;]*>)?\s*\*\s*>\([^,;)]*)"
                         R"(|mem(?:cpy|set|move)\(\s*(?:reinterpret_cast|static_cast|const_cast)<[^,;]*)"
                         R"(|\((?:float|double|int|bool|char|std::u?int\w+|Va)\s*\*\)[^,;)]*)"
                         R"(|WriteProcessMemory|VirtualProtect\w*|Interlocked\w+|SetValue|FindVar|ICvar|VEngineCvar|r_portalsopenall|mat_motion_blur_enabled)");
    // Not blind.
    for (const char* const writes : {"*reinterpret_cast<int*>(at + 0x30) = 1;", "auto* v = reinterpret_cast<float*>(at);", "std::memcpy(reinterpret_cast<void*>(at), &one, 4);",
                                     "*(int*)(at) = 1;", "*static_cast<std::atomic<int>*>(p) = 1;", "WriteProcessMemory(self, p, &one, 4, 0);"})
        CHECK(std::regex_search(std::string(writes), way));
    std::multiset<std::string> now;
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(UHT_SOURCE_DIR)) {
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string text = std::regex_replace(std::string{std::istreambuf_iterator<char>(in), {}}, comment, "");
        ++files;
        for (std::sregex_iterator m(text.begin(), text.end(), way), end; m != end; ++m) now.insert(entry.path().filename().string() + " " + m->str());
    }
    CHECK(files > 30 && now == known);
    for (const std::string& n : now)
        if (!known.contains(n)) std::printf("     new: %s\n", n.c_str());
}

}  // namespace

void TwoEyesTests() {
    TestFlat();
    TestOffAsBefore();
    TestDeep();
    TestInside();
    TestRaised();
    TestReticle();
    TestScope();
    TestOwnScope();
    TestNested();
    TestAbandoned();
    TestLeftOnTheStack();
    TestUnfit();
    TestDrawArguments();
    TestPushed();
    TestWorldList();
    TestNoSettings();
}
