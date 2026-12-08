// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "pose_applier.h"

// The lean is kept out of what Black & White's own camera stays out of, and
// nothing else: the land, and the camera volumes the camera modes register
// (black-and-white-headtracking src/lean_trace.h). Both are asked through the
// game's own functions. The eye is held above the land by the game camera's
// radius, or by the near plane's reach where that is larger, since land
// inside it is clipped away.
namespace uht::lionhead::lean {

// The query for the pose applier, in its frame (view_types.h). The game thread.
uht::view::LeanQuery Query();

}  // namespace uht::lionhead::lean
