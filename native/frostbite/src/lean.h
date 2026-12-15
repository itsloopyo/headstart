// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "pose_applier.h"

// Keeps a lean out of walls with the game's own line cast (ray.h): a ball of `radiusCm` swept along the lean from the
// clean eye.
namespace uht::frostbite::lean {

// After ray::Install. The query is asked under the view's lock only.
uht::view::LeanQuery Query(double radiusCm);

}  // namespace uht::frostbite::lean
