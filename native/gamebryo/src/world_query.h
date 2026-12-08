// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <initializer_list>

#include <cameraunlock/math/vec3.h>

namespace uht::gamebryo {

struct WorldHit {
    bool queried = false;
    bool blocked = false;
    float distance = 0.0f;  // game units along the ray
};

// The direction a ray is cast along. Havok's heightfield walks a ray cell by
// cell, dividing by each of its components, and a ray along a world axis (the
// player facing due north at pitch 0 casts 3e-14 1 4e-6) comes back from
// Fallout 3's landscape with a fraction of -0.004 or -4956. So no component is
// smaller than kMinRayComponent (keeping its sign): a turn of at most 0.06
// degrees, which moves the hit by less than a pixel. Unit length out.
constexpr float kMinRayComponent = 1e-3f;
inline cameraunlock::math::Vec3 CastDirection(cameraunlock::math::Vec3 ray) {
    for (float* c : {&ray.x, &ray.y, &ray.z})
        if (std::fabs(*c) < kMinRayComponent) *c = std::signbit(*c) ? -kMinRayComponent : kMinRayComponent;
    return ray * (1.0f / std::sqrt(ray.x * ray.x + ray.y * ray.y + ray.z * ray.z));
}

// A ray through the game's Havok world on the player's own collision group,
// against the camera layer (`cameraCollision`, what keeps a lean out of walls)
// or the projectile layer (what a shot would hit). World units and axes.
// After fallout-new-vegas-headtracking src/world_query.cpp.
WorldHit TraceWorld(const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float distance,
                    bool cameraCollision);

}  // namespace uht::gamebryo
