// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discovery.h"
#include "given_view.h"
#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/unreal/ue_reflection.h>

// The widgets The Ascent pins to things in the world: enemy levels and health
// bars, damage numbers, a drone's and a deployable's bar. The game projects
// their points itself and divides by the depth with its sign dropped, which its
// own camera, over everyone's heads, never notices. From the player's eyes a
// point behind lands in the picture, and slides the wrong way as the view turns.
namespace uht::ascent::markers {

namespace cu = ::cameraunlock::unreal;

// A point less than this far ahead of the eye, in cm, has no place in the picture.
inline constexpr double kNearestAhead = 1.0;

inline bool OutOfPicture(const view::GivenView& v, const cu::FVector& point) {
    const cu::FVector ahead = cu::QuatRotateVec(cu::QuatFromEulerDeg(v.rotation.Pitch, v.rotation.Yaw, v.rotation.Roll), {1, 0, 0});
    const double depth = (point.X - v.location.X) * ahead.X + (point.Y - v.location.Y) * ahead.Y + (point.Z - v.location.Z) * ahead.Z;
    return depth < kNearestAhead;
}

// When the placement function is not found in this build, the log says so and
// the widgets stay the game's.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code);

}  // namespace uht::ascent::markers
