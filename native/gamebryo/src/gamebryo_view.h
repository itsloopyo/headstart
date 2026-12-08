// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "gamebryo_profile.h"
#include "trackers.h"

namespace uht::gamebryo::view {

// Hooks the render path discovery found (live::Set first) and starts putting
// the head pose on the world camera. Throws when a hook does not go in.
void Install(uht::view::Trackers& trackers, const Config& config, profile::Profile profile);

}  // namespace uht::gamebryo::view
