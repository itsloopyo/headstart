// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "idtech_discovery.h"
#include "idtech_profile.h"
#include "trackers.h"

// The head pose on the view the renderer draws. The detour around the bad
// FOVs function writes the tracked eye and axis into the view it is handed,
// lets the renderer build the frame from them, and puts the game's own view
// back when it returns, so aim, traces and everything else the game reads
// stay on the clean view: look and aim are decoupled by construction.
namespace uht::idtech::view_hook {

void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, view::Trackers& trackers, profile::Profile profile,
             double lightMultiplier);

}  // namespace uht::idtech::view_hook
