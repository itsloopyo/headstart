// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <stdexcept>

#include "check.h"
#include "game.h"
#include "lean.h"
#include "rise.h"

namespace {

// A ceiling this many metres over the ground, or none.
double g_ceilingM = 0;
int g_casts = 0;
bool g_refuses = false;

}  // namespace

// In place of the game's.
namespace uht::red::game {

Cast Raycast(const float from[3], const float to[3], Against, float hit[3]) {
    ++g_casts;
    if (g_refuses) throw std::runtime_error("refused");
    if (g_ceilingM <= 0 || from[2] > g_ceilingM || to[2] < g_ceilingM) return Cast::Miss;
    hit[0] = from[0];
    hit[1] = from[1];
    hit[2] = static_cast<float>(g_ceilingM);
    return Cast::Hit;
}

}  // namespace uht::red::game

namespace uht::red::lean_tests {

void Run() {
    profile::Profile p;
    p.collision.enabled = true;
    p.collision.radiusCm = 10;
    const uht::view::LeanQuery lean = lean::Query(p), rest = lean::RestQuery(p);
    // From 160 cm, 30 cm up, under a ceiling at 185 cm.
    const auto ask = [](const uht::view::LeanQuery& q) { return q.query(q.context, {0, 0, 160}, {0, 0, 1}, 30); };
    g_ceilingM = 1.85;

    // How high the eyes are has its answer in the first frame, and leaves the lean's alone.
    lean::SetAside(3.6);
    const auto first = ask(rest);
    CHECK(first.queried && first.blocked && std::fabs(first.distance - (25 - 10 - 3.6)) < 0.01);

    // The lean's comes from the frame before, which was not in a headset yet, and is still kept as far off as the eyes need.
    lean::SetAside(0);
    ask(lean);
    lean::Cast();
    lean::SetAside(3.6);
    for (int i = 0; i < 2; ++i) {
        const auto o = ask(lean);
        CHECK(o.blocked && std::fabs(o.distance - (25 - 10 - 3.6)) < 0.01);
        lean::Cast();
    }
    // It is cast once for each time it is asked.
    const int casts = g_casts;
    lean::Cast();
    CHECK(g_casts == casts);

    // The head over the clean eye, a frame at a time, `up` in cm of the world.
    const auto rises = [&](eyes::Rise& rise, double seconds, bool stands, double eyeCm, double players = 30, bool aims = false) {
        rise.Want(14, stands, players, aims, seconds);
        const auto up = rise.Under({0, 0, eyeCm}, {0, 0, rise.Wanted()}, rest);
        CHECK(up.X == 0 && up.Y == 0);
        return up.Z;
    };
    lean::SetAside(3.6);
    {
        g_ceilingM = 0;
        eyes::Rise rise;
        double now = 1, last = rises(rise, now, true, 160);
        CHECK(std::fabs(last - 44) < 0.01);
        // Under a lintel at 210 cm the head comes down to 14.6 cm below it, at a pace, and is never within 5 cm of it.
        g_ceilingM = 2.1;
        for (int i = 0; i < 20; ++i) {
            const double up = rises(rise, now += 1.0 / 90, true, 160);
            CHECK(last - up <= 180.0 / 90 + 0.01 && up <= 50 - 5 + 0.01);
            last = up;
        }
        CHECK(std::fabs(last - (50 - 14.6)) < 0.01);
        // One so low that the eye would be in it, at once.
        g_ceilingM = 1.9;
        CHECK(std::fabs(rises(rise, now += 1.0 / 90, true, 160) - 25) < 0.01);
        // Closer than the room that is kept over the eye, down to where it is not inside.
        for (const double overCm : {12.0, 6.0, 3.0}) {
            g_ceilingM = 0;
            eyes::Rise under;
            double at = 1;
            rises(under, at, true, 160);
            g_ceilingM = (160 + overCm) / 100;
            CHECK(std::fabs(rises(under, at += 1.0 / 90, true, 160) - std::max(0.0, overCm - 5)) < 0.01);
            for (int i = 0; i < 20; ++i) rises(under, at += 1.0 / 90, true, 160);
            CHECK(rises(under, at += 1.0 / 90, true, 160) == 0);
        }
        // A load goes straight to what fits.
        g_ceilingM = 1.95;
        CHECK(std::fabs(rises(rise, now += 1.0 / 90, true, 1600) - 44) < 0.01);
        CHECK(std::fabs(rises(rise, now += 1.0 / 90, true, 160) - (35 - 14.6)) < 0.01);
        // V's own height is part of it, with nothing set by the player.
        g_ceilingM = 0;
        eyes::Rise own;
        CHECK(std::fabs(rises(own, 1, true, 160, 0) - 14) < 0.01 && rises(own, 2, false, 160, 0) < 14);
        eyes::Rise crouched;
        CHECK(rises(crouched, 1, false, 160, 0) == 0);
    }

    g_ceilingM = 0;
    CHECK(!ask(rest).blocked);
    p.collision.enabled = false;
    CHECK(!lean::Query(p).query && !lean::RestQuery(p).query);

    // The first cast that fails is the last one.
    g_refuses = true;
    CHECK(!ask(rest).queried);
    const int refused = g_casts;
    CHECK(!ask(rest).queried && g_casts == refused);
}

}  // namespace uht::red::lean_tests
