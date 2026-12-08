// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "pose_applier.h"

// The game's world trace as the lean clamp's query: a sphere swept out of line
// traces (cameraunlock-core lean_line_sweep.h) with the mask the
// "bullettrace" script function uses, skipping the player: a lean stops short
// of walls and of characters alike. Game thread, from
// the draw of the 3D view.
namespace uht::iw::lean {

uht::view::LeanQuery Query(const found::Trace& trace, double radiusCm);

}  // namespace uht::iw::lean
