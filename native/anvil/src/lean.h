// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/camera/lean_clamp.h>

#include "discover.h"

// Keeps a lean out of walls with the game's own ray cast, the one its firearm
// casts a shot with, and with the firearm's collision flags. Unlike the
// firearm it leaves no entity out and takes the nearest hit of any kind, so a
// lean can also stop at a character. A ray has no width: the standoff is
// carried here.
namespace uht::anvil::lean {

// The arithmetic of one cast's answer, with no game in it. `along` is how far
// down the lean the nearest hit is and `approach` the cosine of the angle the
// lean meets its surface at, both for a cast `range` long; all lengths in one
// unit. The lean is stopped `standoff` short of the surface along its normal.
struct Hit {
    bool hit = false;
    float along = 0, approach = 1;
};
// A surface met at a glancing angle is `standoff` / cosine further down the
// lean than the eye may go; flooring the cosine bounds how far that reaches.
constexpr float kMinApproach = 0.25f;
// How far a cast for a lean of `lean` has to look to find every surface the
// eye could come within `standoff` of: one met at the floor's angle stops the
// eye `standoff` / kMinApproach short of where the ray meets it.
inline float Range(float lean, float standoff) { return lean + standoff / kMinApproach; }
cameraunlock::camera::LeanObstruction Answer(const Hit& hit, float range, float standoff);

// What a cast is made in: the world of the camera being published.
struct Context {
    std::uintptr_t world = 0;
};

// Takes the ray cast discovery found and the standoff in centimetres.
void Install(const found::Ray& ray, double standoffCm);
// A LeanQueryFn in the shared frame (centimetres); `context` is a Context. It
// calls into the game on the calling thread.
cameraunlock::camera::LeanObstruction Query(void* context, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction,
                                            float maxDistance);

}  // namespace uht::anvil::lean
