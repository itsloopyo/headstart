// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/memory/exe_mapper.h>

#include "cache_gate.h"
#include "cathode_math.h"
#include "check.h"
#include "code.h"
#include "discover.h"
#include "hud_viewport.h"
#include "profile.h"

using namespace uht::cathode;
using uht::kPi;
using uht::test::Near;
using uht::Rot;
using uht::Vec3;

namespace {

Quat AboutAxis(double x, double y, double z, double deg) {
    const double h = deg * kPi / 360.0;
    return {x * std::sin(h), y * std::sin(h), z * std::sin(h), std::cos(h)};
}

bool SameRotation(const Quat& a, const Quat& b) {
    return std::fabs(std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) - 1.0) < 1e-9;
}

// The engine's +z is forward, +x right, +y up (world up), metres; the shared
// frame is X forward, Y right, Z up, centimetres.
void TheAxesMapOntoTheSharedFrame() {
    Camera c;
    c.eye = {1, 2, 3};
    Vec3 eye;
    Rot rot;
    ToShared(c, eye, rot);
    CHECK(Near(eye.x, 300) && Near(eye.y, 100) && Near(eye.z, 200));
    CHECK(Near(rot.pitch, 0) && Near(rot.yaw, 0) && Near(rot.roll, 0));
}

// Turning about world up towards +x (screen right) is a yaw to the right;
// turning the forward towards +y is a pitch up.
void TurnsReadWithTheirSigns() {
    Vec3 eye;
    Rot rot;
    Camera right;
    right.orientation = AboutAxis(0, 1, 0, 30);
    CHECK(right.Forward().x > 0.4);
    ToShared(right, eye, rot);
    CHECK(Near(rot.yaw, 30, 1e-6) && Near(rot.pitch, 0, 1e-6) && Near(rot.roll, 0, 1e-6));
    Camera up;
    up.orientation = AboutAxis(1, 0, 0, -20);
    CHECK(up.Forward().y > 0.3);
    ToShared(up, eye, rot);
    CHECK(Near(rot.pitch, 20, 1e-6) && Near(rot.yaw, 0, 1e-6));
}

void AViewRoundTrips() {
    Camera c;
    c.eye = {-12.5, 1.6, 40.25};
    c.orientation = Mul(AboutAxis(0, 1, 0, 137), Mul(AboutAxis(1, 0, 0, 25), AboutAxis(0, 0, 1, -8)));
    Vec3 eye;
    Rot rot;
    ToShared(c, eye, rot);
    const Camera back = FromShared(eye, rot);
    CHECK(SameRotation(back.orientation, c.orientation));
    CHECK(Near(back.eye.x, c.eye.x, 1e-9) && Near(back.eye.y, c.eye.y, 1e-9) && Near(back.eye.z, c.eye.z, 1e-9));
    const Quat flipped{-c.orientation.x, -c.orientation.y, -c.orientation.z, -c.orientation.w};
    const Quat same = SameHemisphere(flipped, c.orientation);
    CHECK(Near(same.w, c.orientation.w) && Near(same.x, c.orientation.x));
}

// The aim's point straight ahead of the clean camera lands where the drawn
// camera, turned right, sees it: left of the middle, at the turn's angle.
void TheAimProjectsThroughTheDrawnView() {
    Camera clean;
    clean.eye = {0, 1.6, 0};
    const double tanHalfY = std::tan(30.0 * kPi / 180.0), tanHalfX = tanHalfY * 16.0 / 9.0;
    const auto centre = Project(clean, AimPoint(clean, 5.0), tanHalfX, tanHalfY);
    CHECK(centre && Near(centre->x, 0) && Near(centre->y, 0));
    Camera turned = clean;
    turned.orientation = AboutAxis(0, 1, 0, 20);
    const auto at = Project(turned, AimPoint(clean, std::nullopt), tanHalfX, tanHalfY);
    CHECK(at && Near(at->x, -std::tan(20.0 * kPi / 180.0) / tanHalfX, 1e-6) && Near(at->y, 0, 1e-9));
    // A lean of 0.3 m right moves the near point left by its parallax.
    Camera leaned = clean;
    leaned.eye.x += 0.3;
    const auto close = Project(leaned, AimPoint(clean, 2.0), tanHalfX, tanHalfY);
    CHECK(close && Near(close->x, -0.3 / 2.0 / tanHalfX, 1e-9));
    Camera behind = clean;
    behind.orientation = AboutAxis(0, 1, 0, 180);
    CHECK(!Project(behind, AimPoint(clean, 5.0), tanHalfX, tanHalfY));
}

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"cathode\"\nanticheat = []\n";

void TheProfileNamesLayersAndOverlays() {
    const profile::Profile d = profile::Parse(kGame, "test.toml");
    CHECK(d.collision.enabled && d.collisionLayer == "COL_CAMERA" && d.reticleLayer.empty() && d.hud.overlays.empty());
    const profile::Profile p = profile::Parse(kGame + "[collision]\nlayer = \"COL_STANDARD\"\n[reticle]\nlayer = \"COL_BALLISTICS\"\n"
                                                      "distance_m = 50\n[hud]\noverlays = [\"a\", \"b\"]\n",
                                              "test.toml");
    CHECK(p.collisionLayer == "COL_STANDARD" && p.reticleLayer == "COL_BALLISTICS" && Near(p.reticle.distanceCm, 5000));
    CHECK(p.hud.overlays.size() == 2);
    CHECK(ThrowsWith(kGame + "[collision]\nlayer = \"CAMERA\"\n", "must be a COL_ name"));
    CHECK(ThrowsWith(kGame + "[reticle]\ndistance_m = 50\n", "needs the layer"));
    CHECK(ThrowsWith(kGame + "[hud]\noverlays = [\"a\"]\n", "needs [reticle]"));
    // Where the movie and its viewport are is read from the code, never named.
    CHECK(ThrowsWith(kGame + "[reticle]\nlayer = \"COL_BALLISTICS\"\n[hud]\noverlays = [\"a\"]\nplayer = 8\n", "no key 'player'"));
    CHECK(ThrowsWith(kGame + "[reticle]\nlayer = \"COL_BALLISTICS\"\n[hud]\noverlays = [\"a\"]\nviewport = 0x50\n", "no key 'viewport'"));
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 8\n", "no key 'radius'"));
}

void TheModifierValuesRead() {
    const profile::Profile p = profile::Parse(kGame + "[modifier]\ngate = [47, 48]\naiming = [3]\n", "test.toml");
    const std::vector<std::uint32_t> gate{47, 48}, aiming{3};
    CHECK(p.modifier && p.modifier->gate == gate && p.modifier->aiming == aiming);
    CHECK(!profile::Parse(kGame, "test.toml").modifier);
    // Where the game keeps it is found in its code (FindModifier), never named by the profile.
    CHECK(ThrowsWith(kGame + "[modifier]\noffset = 0x3E8\ngate = [47]\n", "no key 'offset'"));
    CHECK(ThrowsWith(kGame + "[modifier]\n", "needs gate or aiming"));
    CHECK(ThrowsWith(kGame + "[modifier]\ngate = [3]\naiming = [3]\n", "cannot both"));
    CHECK(ThrowsWith(kGame + "[modifier]\ngate = [-1]\n", "whole numbers"));
    CHECK(ThrowsWith(kGame + "[modifier]\ngate = [65536]\n", "whole numbers"));
    CHECK(profile::Parse(kGame + "[modifier]\ngate = [65535]\n", "test.toml").modifier->gate.front() == 65535);
    CHECK(ThrowsWith(kGame + "[modifier]\ngate = 1\n", "must be a list"));
    const std::string hud = "[reticle]\nlayer = \"COL_BALLISTIC_TEST\"\n[hud]\noverlays = [\"a\", \"b\"]\n";
    const std::string aims = "[modifier]\naiming = [3]\n";
    CHECK(ThrowsWith(kGame + hud + "while_aiming = [\"c\"]\n" + aims, "not one of its overlays"));
    CHECK(ThrowsWith(kGame + hud + "while_aiming = [\"a\"]\n", "needs [modifier] aiming"));
    CHECK(ThrowsWith(kGame + hud + "while_aiming = [\"a\", \"a\"]\n" + aims, "'a' twice"));
    CHECK(profile::Parse(kGame + hud + "while_aiming = [\"a\"]\n" + aims, "test.toml").hud.whileAiming.size() == 1);
}

// CATHODE_AI_EXE names AI.exe. Its follow modifier is where a hardware write
// watch caught the game setting it (run w1, 2026-11-25): +0x1EC in the
// behavior the game's lookup at 0x4293B0 finds. In that run the behavior sat
// at +0x1FC in the camera, which puts the modifier at +0x3E8 from it, the
// offset the profile held.
void TheGamesCodeShowsWhereTheModifierIsKept() {
    const char* path = std::getenv("CATHODE_AI_EXE");
    if (!path || !*path) {
        std::printf("No exe named in CATHODE_AI_EXE: the check of AI.exe's follow modifier did not run.\n");
        return;
    }
    try {
        const cameraunlock::memory::MappedExe m = cameraunlock::memory::MapExe(path, cameraunlock::memory::PointersAt::WhereItLies);
        const found::Found f = found::Discover(uht::obscure::code::Code(uht::obscure::code::FromHeaders(m.Address())));
        CHECK(f.modifier.value.has_value());
        if (!f.modifier.value) {
            std::printf("%s: %s\n", path, f.modifier.why.c_str());
            return;
        }
        const found::Modifier& at = *f.modifier.value;
        const auto find = static_cast<std::uintptr_t>(at.find - m.Address() + m.PreferredBase());
        CHECK(find == 0x4293B0 && at.requested == 0x1EC);
        CHECK(std::string(reinterpret_cast<const char*>(at.type)) == "FollowBehavior" && std::string(reinterpret_cast<const char*>(at.name)) == "Follow");
        std::printf("%s: the follow behavior found by 0x%X keeps the modifier asked of it at +0x%X\n", path, static_cast<unsigned>(find),
                    static_cast<unsigned>(at.requested));
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("%s: %s\n", path, e.what());
    }
}

// The view's halves from the publish's vertical field of view and the frame's
// shape; none for a field of view no frame is drawn with, or no shape.
void TheHalvesComeFromTheVerticalFov() {
    const auto h = TanHalvesOf(60, 16.0 / 9.0);
    CHECK(h && Near(h->y, std::tan(30.0 * kPi / 180.0), 1e-12) && Near(h->x, h->y * 16.0 / 9.0, 1e-12));
    CHECK(Near(HorizontalFovDeg(h), 2.0 * std::atan(h->x) * 180.0 / kPi, 1e-12));
    CHECK(Near(HorizontalFovDeg(TanHalvesOf(90, 1.0)), 90, 1e-9));
    CHECK(!TanHalvesOf(1, 1.0) && !TanHalvesOf(170, 1.0) && !TanHalvesOf(std::nan(""), 1.0) && !TanHalvesOf(60, std::nullopt));
    CHECK(TanHalvesOf(1.001, 1.0) && TanHalvesOf(169.999, 1.0));
    CHECK(HorizontalFovDeg(std::nullopt) == 0.0);
}

// An overlay's origin moves by half its size per unit of NDC, y flipped, off
// the origin the game drew it at; without an aim it goes back there. What the
// game writes over it, or a new player, is the new baseline.
void TheViewportFollowsTheAim() {
    hud::Baseline base;
    hud::Viewport v{1920, 1080, 10, 20, 1000, 500};
    hud::Origin o = base.Next(1, v, Ndc{0.5, 0.5});
    CHECK(o.left == 260 && o.top == -105 && base.shifted && base.left == 10 && base.top == 20);
    v.left = o.left, v.top = o.top;
    o = base.Next(1, v, Ndc{-0.25, 0.0});
    CHECK(o.left == -115 && o.top == 20 && base.left == 10);
    v.left = o.left, v.top = o.top;
    o = base.Next(1, v, std::nullopt);
    CHECK(o.left == 10 && o.top == 20 && !base.shifted);
    v.left = 40, v.top = 50;
    o = base.Next(1, v, Ndc{0.001, -0.001});
    CHECK(base.left == 40 && base.top == 50 && o.left == 41 && o.top == 50);
    v.left = o.left, v.top = o.top;
    o = base.Next(2, v, std::nullopt);
    CHECK(base.left == 41 && base.top == 50 && o.left == 41 && !base.shifted);
    CHECK(hud::Plausible({1920, 1080, 0, 0, 1920, 1080}) && hud::Plausible({320, 200, 0, 0, 640, 400}));
    CHECK(!hud::Plausible({319, 1080, 0, 0, 1, 1}) && !hud::Plausible({1920, 199, 0, 0, 1, 1}) && !hud::Plausible({16385, 1080, 0, 0, 1, 1}));
    CHECK(!hud::Plausible({1920, 1080, 0, 0, 0, 1}) && !hud::Plausible({1920, 1080, 0, 0, 3841, 1}) && !hud::Plausible({1920, 1080, 0, 0, 1, 2161}));
}

// The lamp's turn: the head's turn scaled about the same axis.
void TheLightLeadsTheHead() {
    const Quat clean{0, 0, 0, 1};
    const double h = 20.0 * kPi / 360.0;
    const Quat drawn{0, std::sin(h), 0, std::cos(h)};  // 20 degrees about up
    const V3 f = Rotate(ScaledTurn(clean, drawn, 1.5), {0, 0, 1});
    CHECK(Near(std::atan2(f.x, f.z) * 180.0 / kPi, 30.0, 1e-6));
    const Quat same = ScaledTurn(drawn, drawn, 1.5);
    CHECK(Near(same.y, drawn.y, 1e-9) && Near(same.w, drawn.w, 1e-9));
    const Quat one = ScaledTurn(clean, drawn, 1.0);
    CHECK(Near(one.y, drawn.y, 1e-9) && Near(one.w, drawn.w, 1e-9));
}

// The first gameplay task in puts the clean cache on and the last one out
// takes it off; a second one in at the same time does neither.
void TheGateRunsFirstAndLastOncePerTurn() {
    CacheGate gate;
    int first = 0, last = 0;
    gate.Enter(CacheGate::kGameplay, [&] { ++first; });
    gate.Enter(CacheGate::kGameplay, [&] { ++first; });
    bool gameplayIn = false;
    gate.Locked([&](bool in) { gameplayIn = in; });
    CHECK(first == 1 && gameplayIn);
    gate.Leave([&] { ++last; });
    CHECK(last == 0);
    gate.Leave([&] { ++last; });
    gate.Locked([&](bool in) { gameplayIn = in; });
    CHECK(last == 1 && !gameplayIn);
}

// Gameplay tasks and render jobs on many threads: no render job ever sees the
// clean cache, and no gameplay task ever runs beside a render job.
void TheGateKeepsGameplayAndRenderApart() {
    CacheGate gate;
    bool clean = false;
    std::atomic<int> in[2] = {0, 0};
    std::atomic<int> overlaps{0}, renderSawClean{0}, gameplaySawDrawn{0};
    std::vector<std::thread> threads;
    for (int k = 0; k < 8; ++k)
        threads.emplace_back([&, k] {
            const auto side = k % 2 ? CacheGate::kRender : CacheGate::kGameplay;
            for (int i = 0; i < 3000; ++i) {
                if (side == CacheGate::kRender) {
                    gate.Enter(side, [] {});
                } else {
                    gate.Enter(side, [&] { clean = true; });
                }
                ++in[side];
                if (in[1 - side] > 0) ++overlaps;
                if (side == CacheGate::kRender && clean) ++renderSawClean;
                if (side == CacheGate::kGameplay && !clean) ++gameplaySawDrawn;
                --in[side];
                if (side == CacheGate::kRender) {
                    gate.Leave([] {});
                } else {
                    gate.Leave([&] { clean = false; });
                }
            }
        });
    for (auto& t : threads) t.join();
    CHECK(overlaps == 0 && renderSawClean == 0 && gameplaySawDrawn == 0);
    CHECK(gate.Waiting(CacheGate::kGameplay) == 0 && gate.Waiting(CacheGate::kRender) == 0);
}

// Spins until pred holds or five seconds pass; false when they passed.
template <class P>
bool Until(P pred) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!pred())
        if (std::chrono::steady_clock::now() > end) return false;
        else std::this_thread::yield();
    return true;
}

// A render job waiting on a gameplay task goes in before a gameplay task that
// came after it, so a stream of gameplay tasks cannot hold the render jobs off.
void TheGateLetsAWaitingRenderJobInFirst() {
    CacheGate gate;
    std::mutex m;
    std::string order;
    gate.Enter(CacheGate::kGameplay, [] {});
    std::thread render([&] {
        gate.Enter(CacheGate::kRender, [] {});
        {
            std::lock_guard<std::mutex> l(m);
            order += "R";
        }
        gate.Leave([] {});
    });
    CHECK(Until([&] { return gate.Waiting(CacheGate::kRender) == 1; }));
    std::thread gameplay([&] {
        gate.Enter(CacheGate::kGameplay, [] {});
        {
            std::lock_guard<std::mutex> l(m);
            order += "G";
        }
        gate.Leave([] {});
    });
    CHECK(Until([&] { return gate.Waiting(CacheGate::kGameplay) == 1; }));
    gate.Leave([] {});
    render.join();
    gameplay.join();
    CHECK(order == "RG");
}

// Every render job waiting when the turn passes goes in at once, though a
// gameplay task waits behind them.
void TheGateLetsEveryWaitingRenderJobInTogether() {
    CacheGate gate;
    std::atomic<int> renderIn{0}, renderTogether{0}, renderOut{0};
    std::atomic<bool> gameplayAfterRender{false};
    gate.Enter(CacheGate::kGameplay, [] {});
    std::vector<std::thread> render;
    for (int k = 0; k < 3; ++k)
        render.emplace_back([&] {
            gate.Enter(CacheGate::kRender, [] {});
            ++renderIn;
            if (Until([&] { return renderIn == 3; })) ++renderTogether;
            ++renderOut;
            gate.Leave([] {});
        });
    CHECK(Until([&] { return gate.Waiting(CacheGate::kRender) == 3; }));
    std::thread gameplay([&] {
        gate.Enter(CacheGate::kGameplay, [] {});
        gameplayAfterRender = renderOut == 3;
        gate.Leave([] {});
    });
    CHECK(Until([&] { return gate.Waiting(CacheGate::kGameplay) == 1; }));
    gate.Leave([] {});
    for (auto& t : render) t.join();
    gameplay.join();
    CHECK(renderTogether == 3 && gameplayAfterRender);
}

// A task the game runs inside another of its side on the same thread goes
// straight in, though the other side waits; one of the other side throws.
void TheGateLetsATaskInsideAnotherIn() {
    CacheGate gate;
    std::atomic<bool> renderIn{false};
    gate.Enter(CacheGate::kGameplay, [] {});
    std::thread render([&] {
        gate.Enter(CacheGate::kRender, [] {});
        renderIn = true;
        gate.Leave([] {});
    });
    CHECK(Until([&] { return gate.Waiting(CacheGate::kRender) == 1; }));
    int first = 0, last = 0;
    gate.Enter(CacheGate::kGameplay, [&] { ++first; });
    bool threw = false;
    try {
        gate.Enter(CacheGate::kRender, [] {});
    } catch (const std::logic_error&) {
        threw = true;
    }
    gate.Leave([&] { ++last; });
    CHECK(first == 0 && last == 0 && threw && !renderIn);
    gate.Leave([] {});
    render.join();
    CHECK(renderIn);
}

std::wstring Wide(const char* s) { return std::wstring(s, s + std::char_traits<char>::length(s)); }

void TheShippedProfileLoadsForTheGame() {
    const profile::Profile p = profile::Load(Wide(UHT_CATHODE_PROFILES), L"AI.exe");
    CHECK(p.name == "Alien: Isolation" && p.anticheat && p.anticheat->empty());
    CHECK(p.reticleLayer == "COL_BALLISTIC_TEST" && p.hud.overlays.size() == 2 && p.hud.whileAiming.size() == 1);
    CHECK(p.modifier && p.modifier->gate.size() == 3 && p.modifier->aiming.front() == 3);
    CHECK(profile::Load(Wide(UHT_CATHODE_PROFILES), L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

}  // namespace

int main() {
    uht::test::Run("TheAxesMapOntoTheSharedFrame", [] { TheAxesMapOntoTheSharedFrame(); });
    uht::test::Run("TurnsReadWithTheirSigns", [] { TurnsReadWithTheirSigns(); });
    uht::test::Run("AViewRoundTrips", [] { AViewRoundTrips(); });
    uht::test::Run("TheAimProjectsThroughTheDrawnView", [] { TheAimProjectsThroughTheDrawnView(); });
    uht::test::Run("TheProfileNamesLayersAndOverlays", [] { TheProfileNamesLayersAndOverlays(); });
    uht::test::Run("TheShippedProfileLoadsForTheGame", [] { TheShippedProfileLoadsForTheGame(); });
    uht::test::Run("TheModifierValuesRead", [] { TheModifierValuesRead(); });
    uht::test::Run("TheGamesCodeShowsWhereTheModifierIsKept", [] { TheGamesCodeShowsWhereTheModifierIsKept(); });
    uht::test::Run("TheLightLeadsTheHead", [] { TheLightLeadsTheHead(); });
    uht::test::Run("TheHalvesComeFromTheVerticalFov", [] { TheHalvesComeFromTheVerticalFov(); });
    uht::test::Run("TheViewportFollowsTheAim", [] { TheViewportFollowsTheAim(); });
    uht::test::Run("TheGateRunsFirstAndLastOncePerTurn", [] { TheGateRunsFirstAndLastOncePerTurn(); });
    uht::test::Run("TheGateKeepsGameplayAndRenderApart", [] { TheGateKeepsGameplayAndRenderApart(); });
    uht::test::Run("TheGateLetsAWaitingRenderJobInFirst", [] { TheGateLetsAWaitingRenderJobInFirst(); });
    uht::test::Run("TheGateLetsEveryWaitingRenderJobInTogether", [] { TheGateLetsEveryWaitingRenderJobInTogether(); });
    uht::test::Run("TheGateLetsATaskInsideAnotherIn", [] { TheGateLetsATaskInsideAnotherIn(); });
    return uht::test::Tally();
}
