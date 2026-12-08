// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "pose_applier.h"

// The lean is kept out of the level's walls and, when `objects` was found,
// the objects near the player (world.h): a sphere of `radiusCm` swept along
// the lean, made of line casts.
namespace uht::arx::lean {

// The query for the pose applier, in its frame (view_types.h). The game thread.
uht::view::LeanQuery Query(const found::Level& level, const found::Objects* objects, double radiusCm);

}  // namespace uht::arx::lean
