// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/camera/lean_line_sweep.h>

#include "id_discovery.h"
#include "live_objects.h"
#include "pose_applier.h"

// The world query behind the lean clamp in an id Tech 5 game: a sphere swept
// out of line casts (core's LineSweepQuery), each cast the engine's own
// idClip translation on the client game's world clip, skipping the player's
// own entity, as the Wolfenstein mod's lean did
// (wolfenstein-the-new-order-headtracking src/lean_trace.cpp), or in Void
// its own line check against the level, as the Dishonored 2 mod's lean did
// (dishonored-2-headtracking src/voidengine/world_trace.h).
namespace uht::idt {

// The client game's world clip and the entity a trace skips (the player's),
// as the weapon trace has them; `clip` is 0 while either is missing. In Void
// the line check finds the level itself and `level` says one is loaded.
struct WorldClip {
    std::uintptr_t clip = 0;
    std::int32_t pass = 0;
    bool level = false;
};
WorldClip FindWorldClip(const Discovery& d, LiveObject& game);

// The fraction of the segment, engine units, clear of anything `mask` stops,
// by idClip's translation or Void's line check (where `mask` is the flags a
// body must carry); nothing when there is no level to trace or the result is
// not a fraction.
std::optional<float> TraceLine(const Discovery& d, const WorldClip& world, std::uint32_t mask, const Vec3& from, const Vec3& to,
                               const char* label);

class LeanTrace {
public:
    // `cmPerUnit` converts the neutral frame's centimetres to engine units.
    LeanTrace(const Discovery& d, LiveObject& game, std::uint32_t mask, double radiusCm, double cmPerUnit);

    // Frame thread, before the pose is computed: finds this frame's clip and
    // the entity to skip. The query answers "could not run" while either is
    // missing, which the clamp reports.
    void Begin();

    view::LeanQuery Query() { return {&cameraunlock::camera::LineSweepTravelQuery, &sweep_}; }

private:
    static cameraunlock::camera::LineHit Cast(void* self, const cameraunlock::math::Vec3& start,
                                              const cameraunlock::math::Vec3& direction, float length);

    const Discovery& d_;
    LiveObject& game_;
    std::uint32_t mask_;
    double cmPerUnit_;
    cameraunlock::camera::LineSweep sweep_;
    WorldClip world_;
};

}  // namespace uht::idt
