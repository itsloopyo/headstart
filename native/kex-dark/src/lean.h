// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "pose_applier.h"

// The lean is kept out of the level's walls, asked through the engine's
// architecture raycast (raycast.h): a sphere of `radiusCm` swept along the
// lean, made of line casts. Doors and other objects are not in the raycast,
// so a lean can still pass into a closed door, and a cast that starts inside
// a wall reads as clear (raycast.h).
namespace uht::kexdark::lean {

// The query for the pose applier, in its frame (view_types.h). The game thread.
uht::view::LeanQuery Query(const found::Raycast& raycast, double radiusCm);

}  // namespace uht::kexdark::lean
