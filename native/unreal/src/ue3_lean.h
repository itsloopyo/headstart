// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/camera/lean_clamp.h>

#include "ue3_discovery.h"

// The world query behind the lean clamp on UE3: a line from the eye along the
// lean through the engine's own line check (ue3::FindLineCheck), the pawn left
// out. A line has no radius, so the stand-off is taken off the hit, measured
// along the surface's normal: after thief-headtracking src/lean_geometry.h:20-65
// and src/world_trace.cpp:62-95.
namespace uht::ue3lean {

// The shallowest approach the stand-off is divided by; a lean that glancing is
// not the one about to put the eye through the wall.
inline constexpr float kMinApproachCos = 0.2f;

// How far the line is cast for a lean of `lean` held `standoff` off what it
// hits: past the lean, so the surface the eye is about to rest against is seen
// before the eye reaches it.
inline float TraceLength(float lean, float standoff) { return lean + standoff / kMinApproachCos; }

// How far the eye may go along the lean when the line hit `hitDistance` along
// it, on a surface met at `approachCos` (minus the dot of the lean and the
// normal): `standoff` off the surface along its normal. The cosine is bounded
// at both ends, so a normal that is not unit length cannot let the eye closer.
inline float ContactDistance(float hitDistance, float approachCos, float standoff) {
    float cosine = approachCos > kMinApproachCos ? approachCos : kMinApproachCos;
    if (cosine > 1.0f) cosine = 1.0f;
    const float d = hitDistance - standoff / cosine;
    return d < 0.0f ? 0.0f : d;
}

class Trace {
public:
    // `filter` goes in the Params block of a line check that takes one.
    Trace(const ue3::LineCheck& check, std::uint32_t flags, std::uint32_t filter, float standoffCm)
        : check_(check), flags_(flags), filter_(filter), standoff_(standoffCm) {}

    // Game thread, before the clamp runs: the actor the line leaves out, and how much further than ever the eye stays off
    // what the line meets.
    void Set(std::uintptr_t source, float further = 0) {
        source_ = source;
        further_ = further;
    }

    // A cameraunlock::camera::LeanQueryFn; `self` is the Trace. Game thread.
    static cameraunlock::camera::LeanObstruction Query(void* self, const cameraunlock::math::Vec3& start,
                                                       const cameraunlock::math::Vec3& direction, float maxDistance);

    // What the line `length` along `direction` from `start` meets first.
    // Game thread, after Set.
    struct Cast {
        bool queried = false;  // false: no world, no source, or a hit off the line
        bool hit = false;
        float along = 0;  // the hit projected onto the line
        float normal[3] = {};
    };
    Cast Line(const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float length);

private:
    ue3::LineCheck check_;
    std::uint32_t flags_;
    [[maybe_unused]] std::uint32_t filter_;
    float standoff_;
    float further_ = 0;
    std::uintptr_t source_ = 0;
    bool invalidLogged_ = false;
};

}  // namespace uht::ue3lean
