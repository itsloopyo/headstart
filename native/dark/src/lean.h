// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "pose_applier.h"

// The lean is kept out of the level's solid, asked through the engine's cell
// lookup (world.h): a sphere of `radiusCm` swept along the lean, made of line
// casts that each walk the line in short steps. Doors and other objects are
// not in the level's cells, so a lean can still pass into a closed door.
namespace uht::dark::lean {

// The query for the pose applier, in its frame (view_types.h). The game thread.
uht::view::LeanQuery Query(const found::CellLookup& lookup, double radiusCm);

}  // namespace uht::dark::lean
