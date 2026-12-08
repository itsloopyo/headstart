// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/math/vec3.h>

// The lean's wall check as the render camera builder reads it: from an answer
// the camera update cast a frame or so earlier (dunia_update.h).
namespace uht::dunia::lean {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;

// Along `direction` from `start` (cm): blocked at `distance`, the travel
// allowed, or clear for `reach`.
struct Answer {
    math::Vec3 start, direction;
    bool blocked = false;
    float distance = 0, reach = 0;
};

// An answer cast along a way more than 60 degrees from the lean asked about
// says nothing about it: the lean has crossed the middle, where it is small, or
// the view has turned faster than a frame's lag can follow.
constexpr float kSameWay = 0.5f;

// What `a` says about a lean asked now from `start` along `direction`, moved
// by how far the eye has come along the answer's way since it was cast. A way
// too far off holds the lean at the eye until an answer along it comes.
inline cam::LeanObstruction Reuse(const Answer& a, const math::Vec3& start, const math::Vec3& direction, float maxDistance) {
    cam::LeanObstruction out;
    out.queried = true;
    if (math::Vec3::Dot(a.direction, direction) < kSameWay) {
        out.blocked = true;
        return out;
    }
    const float moved = math::Vec3::Dot(start - a.start, a.direction);
    if (a.blocked) {
        out.blocked = true;
        out.distance = std::max(0.0f, a.distance - moved);
    } else if (a.reach - moved < maxDistance) {
        out.blocked = true;
        out.distance = std::max(0.0f, a.reach - moved);
    }
    return out;
}

}  // namespace uht::dunia::lean
