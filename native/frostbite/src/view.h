// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the render's copy of each view only. The loop that queues
// the frame's views calls the view setup once a view (discover.h); that call is
// pointed at the backend, which hands the setup copies of the cull and view
// blocks with the head pose on them. The slot builds its view, projection and
// frustum from those copies, so the render culls and draws from the posed
// camera, while the request, and the camera the game aims and thinks with,
// stay as the game made them.
namespace uht::frostbite::view {

// `module` is the exe's load address. `planes` is where the description holds the near and far planes, or nothing
// when they were not found: the planes the view is drawn with are then not logged. Throws when the call cannot be
// redirected.
void Install(std::uintptr_t module, const found::Found& f, const std::optional<found::Planes>& planes, uht::view::Trackers& trackers,
             const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean);

// Notes the frame's times (discover.h QueueLoop) around each run of the queue loop, for first person. Throws when the
// call to the loop cannot be redirected.
void WatchTimes(std::uintptr_t module, const found::QueueLoop& loop);

}  // namespace uht::frostbite::view
