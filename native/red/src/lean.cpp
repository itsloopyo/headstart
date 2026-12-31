// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <Windows.h>

#include <cmath>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "game.h"
#include "red_frame.h"

namespace uht::red::lean {
namespace {

namespace log = cameraunlock::logging;
using cameraunlock::camera::LeanObstruction;

struct Ask {
    bool asked = false;
    float from[3]{}, to[3]{};
};
SRWLOCK g_lock = SRWLOCK_INIT;
// The lean's line, one a tick.
Ask g_ask;
LeanObstruction g_answer;
bool g_failed = false;

double g_radiusCm = 15, g_asideCm = 0, g_restMetCm = 0;

double KeptOffCm() { return g_radiusCm + g_asideCm; }

Ask AskOf(const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float maxDistance) {
    const double reach = maxDistance + KeptOffCm();
    double from[3], to[3];
    frame::ToRed({start.x, start.y, start.z}, from);
    frame::ToRed({start.x + direction.x * reach, start.y + direction.y * reach, start.z + direction.z * reach}, to);
    Ask ask{true};
    for (int i = 0; i < 3; ++i) {
        ask.from[i] = static_cast<float>(from[i]);
        ask.to[i] = static_cast<float>(to[i]);
    }
    return ask;
}

// How far off the wall itself is.
LeanObstruction Cast(const Ask& ask) {
    LeanObstruction o;
    if (g_failed) return o;
    float hit[3];
    try {
        const game::Cast c = game::Raycast(ask.from, ask.to, game::Against::Lean, hit);
        o.queried = c != game::Cast::Unavailable;
        if (c == game::Cast::Hit) {
            o.blocked = true;
            o.distance = static_cast<float>(100 * std::hypot(hit[0] - ask.from[0], hit[1] - ask.from[1], hit[2] - ask.from[2]));
        }
    } catch (const std::exception& e) {
        g_failed = true;
        log::Line("lean: the line cast failed, so the lean is not kept out of walls: %s", e.what());
        o = {};
    }
    return o;
}

// How far the head may go. What it is kept off by is taken off here and not by the cast, which was asked for by the frame
// before: the first frame in a headset is kept further off than that one was.
LeanObstruction Kept(LeanObstruction o) {
    if (o.blocked) o.distance = static_cast<float>(std::fmax(0.0, o.distance - KeptOffCm()));
    return o;
}

LeanObstruction Asked(void*, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float maxDistance) {
    const Ask ask = AskOf(start, direction, maxDistance);
    AcquireSRWLockExclusive(&g_lock);
    g_ask = ask;
    const LeanObstruction o = g_answer;
    ReleaseSRWLockExclusive(&g_lock);
    return Kept(o);
}

// On the main thread, so there is an answer in the first frame after a load too.
LeanObstruction AskedNow(void*, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float maxDistance) {
    const LeanObstruction o = Cast(AskOf(start, direction, maxDistance));
    if (o.blocked) g_restMetCm = o.distance;
    return Kept(o);
}

}  // namespace

uht::view::LeanQuery Query(const profile::Profile& profile) {
    if (!profile.collision.enabled) return {};
    g_radiusCm = profile.collision.radiusCm;
    return {&Asked};
}

uht::view::LeanQuery RestQuery(const profile::Profile& profile) {
    if (!profile.collision.enabled) return {};
    g_radiusCm = profile.collision.radiusCm;
    return {&AskedNow};
}

void SetAside(double cm) { g_asideCm = cm; }

double RestMetCm() { return g_restMetCm; }

void Cast() {
    AcquireSRWLockExclusive(&g_lock);
    const Ask ask = g_ask;
    g_ask.asked = false;
    ReleaseSRWLockExclusive(&g_lock);
    if (!ask.asked) return;
    const LeanObstruction o = Cast(ask);
    AcquireSRWLockExclusive(&g_lock);
    g_answer = o;
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace uht::red::lean
