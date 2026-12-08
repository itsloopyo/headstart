// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "pose_applier.h"

// The lean is kept out of the world, asked through the engine's own ray
// (ray.h): a sphere of `radiusCm` swept along the lean, made of line casts.
namespace uht::thekla::lean {

// The query for the pose applier, in its frame (view_types.h). The game thread.
uht::view::LeanQuery Query(const found::Ray& ray, double radiusCm);

}  // namespace uht::thekla::lean
