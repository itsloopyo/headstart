// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "pose_applier.h"
#include "rw_math.h"
#include "rw_profile.h"

// The game's own line test (the profile's [collision]): what keeps a lean out
// of the walls, and what the crosshair traces along the aim. Called on the
// game's thread, from the camera's update callbacks.
namespace uht::rw::lean {

struct Hit {
    bool queried = false;  // false when the test could not run
    bool hit = false;
    V3 point, normal;      // game units, world
};

// Takes the profile's line test; `cmPerUnit` turns the lean's centimetres
// into game units. Nothing to do when the profile names none.
void Install(const profile::Profile& p, double cmPerUnit);

// True once Install found a line test.
bool Ready();

// The first thing the line from `from` to `to` meets, the player (or the
// vehicle they are in) skipped; peds are tested when `peds` is set.
Hit Cast(const V3& from, const V3& to, bool peds);

// The query for PoseApplier::Compute: a sphere of the profile's radius swept
// along the lean. Empty when [collision] is off or names no line test.
uht::view::LeanQuery Query();

}  // namespace uht::rw::lean
