// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "config.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what the Evolution engine draws. The camera entity keeps
// its clean place and turn; the view the camera derives from them (the view
// matrix, its axes, the view times the projection, the frustum and the eye)
// is rebuilt with the head on it each time the camera rebuilds it, so what is
// drawn and what is culled agree. Whether any of the game's aim reads the
// derived axes or eye rather than the entity has not been checked.
namespace uht::evolution::view {

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean);

}  // namespace uht::evolution::view
