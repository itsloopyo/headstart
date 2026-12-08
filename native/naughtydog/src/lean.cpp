// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <limits>
#include <string_view>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "view_state.h"

namespace uht::nd::view {
namespace {

namespace log = ::cameraunlock::logging;

void SayLean(std::string_view what) {
    if (what == g->lastLeanSaid) return;
    g->lastLeanSaid = what;
    log::Line("lean: %s", g->lastLeanSaid.c_str());
}

// The lean's wall check: a sphere of the profile's radius swept from the clean eye along the lean, with the engine's
// own cast and the camera's aim probe's filter (the context); the eye may go as far as the sphere first touches
// something, which keeps it the radius off walls ahead of it and off edges beside its path. The game's camera often
// sits nearer than that to the ground or a wall, and the cast then answers a touch at the start of every sweep, which
// held every lean at nothing with the camera low (run c3, 2026-11-12); so a touch at the start holds the lean only
// when the lean closes on the plane it touched, and several touches are read so that one at the start does not hide
// a wall further along.
constexpr int kLeanHits = 8;
constexpr double kAtStartMetres = 0.001;

}  // namespace

cameraunlock::camera::LeanObstruction LeanCast(void* context, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                               float maxDistance) {
    cameraunlock::camera::LeanObstruction out;
    if (g->leanFailed) return out;
    const auto& aim = *static_cast<const cast::Settings*>(context);
    const V3 from = FromSharedDir({start.x, start.y, start.z}) * (1.0 / kCmPerMetre);
    const V3 along = FromSharedDir({direction.x, direction.y, direction.z});
    const double lean = maxDistance / kCmPerMetre, r = g->leanRadius;
    cast::Answer& a = g->castAnswer;
    g->caster->Cast(aim, from, from + along * lean, r, kLeanHits, a);
    if (!a.ran) {
        SayLean("the engine's cast did not finish, so the lean is not kept out of walls this frame");
        return out;
    }
    out.queried = true;
    SayLean("the engine's cast answers");
    if (a.hits.size() > g->mostLeanHits) {
        g->mostLeanHits = a.hits.size();
        log::Line("lean: the engine's cast answered %zu touches for one sweep", a.hits.size());
    }
    double room = std::numeric_limits<double>::infinity();
    const cast::Hit* by = nullptr;
    for (const cast::Hit& h : a.hits) {
        const double reached = h.fraction * lean;
        const V3 centre = from + along * reached;
        const double gap = Length(centre - h.contact);
        if (gap > r + 0.01) {
            g->leanFailed = true;
            log::Line("FATAL: lean: a %.0f cm sphere touched something %.1f cm from its centre, so where a hit touched is not read right",
                      r * kCmPerMetre, gap * kCmPerMetre);
            feature::Off("lean-collision", "where the engine's cast touched could not be read");
            out.queried = false;
            return out;
        }
        const double allowed = reached > kAtStartMetres ? reached : LeanRoom(from, along, centre, h.contact, r);
        if (allowed < room) {
            room = allowed;
            by = &h;
        }
    }
    if (!(room < lean)) return out;
    out.blocked = true;
    out.distance = static_cast<float>(room * kCmPerMetre);
    const std::uint64_t now = GetTickCount64();
    // A lean under a centimetre is the tracker at rest, which touches whatever the game's camera sits against.
    if (maxDistance >= 1.0f && now - g->leanLoggedAt > kLeanLogMs) {
        g->leanLoggedAt = now;
        log::Line("lean: a %.1f cm lean touched something %.1f cm from the eye, %.0f%% of the way along; the eye may go %.1f cm", maxDistance,
                  Length(by->contact - from) * kCmPerMetre, by->fraction * 100.0, room > 0 ? room * kCmPerMetre : 0.0);
    }
    return out;
}

}  // namespace uht::nd::view
