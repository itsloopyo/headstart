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
// One line a tick each.
struct Context {
    double radiusCm = 15.0;
    Ask ask;
    LeanObstruction answer;
};
SRWLOCK g_lock = SRWLOCK_INIT;
Context g_leanLine, g_restLine;
bool g_failed = false;

LeanObstruction Asked(void* context, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                      float maxDistance) {
    auto* ctx = static_cast<Context*>(context);
    const double reach = maxDistance + ctx->radiusCm;
    double from[3], to[3];
    frame::ToRed({start.x, start.y, start.z}, from);
    frame::ToRed({start.x + direction.x * reach, start.y + direction.y * reach, start.z + direction.z * reach}, to);
    AcquireSRWLockExclusive(&g_lock);
    ctx->ask.asked = true;
    for (int i = 0; i < 3; ++i) {
        ctx->ask.from[i] = static_cast<float>(from[i]);
        ctx->ask.to[i] = static_cast<float>(to[i]);
    }
    const LeanObstruction o = ctx->answer;
    ReleaseSRWLockExclusive(&g_lock);
    return o;
}

double g_asideCm = 0;

uht::view::LeanQuery QueryOn(Context& line, const profile::Profile& profile) {
    if (!profile.collision.enabled) return {};
    line.radiusCm = profile.collision.radiusCm;
    return {&Asked, &line};
}

void CastLine(Context& line) {
    AcquireSRWLockExclusive(&g_lock);
    const Ask ask = line.ask;
    line.ask.asked = false;
    ReleaseSRWLockExclusive(&g_lock);
    if (!ask.asked || g_failed) return;
    LeanObstruction o;
    float hit[3];
    try {
        const game::Cast c = game::Raycast(ask.from, ask.to, game::Against::Lean, hit);
        o.queried = c != game::Cast::Unavailable;
        if (c == game::Cast::Hit) {
            const double d = std::sqrt((hit[0] - ask.from[0]) * (hit[0] - ask.from[0]) + (hit[1] - ask.from[1]) * (hit[1] - ask.from[1]) +
                                       (hit[2] - ask.from[2]) * (hit[2] - ask.from[2])) * 100.0;
            o.blocked = true;
            o.distance = static_cast<float>(std::fmax(0.0, d - line.radiusCm - g_asideCm));
        }
    } catch (const std::exception& e) {
        g_failed = true;
        log::Line("lean: the line cast failed, so the lean is not kept out of walls: %s", e.what());
        o = {};
    }
    AcquireSRWLockExclusive(&g_lock);
    line.answer = o;
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace

uht::view::LeanQuery Query(const profile::Profile& profile) { return QueryOn(g_leanLine, profile); }
uht::view::LeanQuery RestQuery(const profile::Profile& profile) { return QueryOn(g_restLine, profile); }

void SetAside(double cm) { g_asideCm = cm; }

void Cast() {
    CastLine(g_restLine);
    CastLine(g_leanLine);
}

}  // namespace uht::red::lean
