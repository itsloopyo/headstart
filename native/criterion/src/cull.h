// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "image_scan.h"
#include "profile.h"

// The game culls the city against the view it computes, while the backend
// draws the head's view: what lies outside the game's frame but inside the
// drawn one was never drawn. The profile's [cull] finds the function that
// hands a view's frustum to the game's frustum test job, and the main view's
// is moved onto the drawn view there (frustum.h); [cull] render_view finds the
// function that fills the render list's camera constants, after which the
// render list's own view-projection is moved onto the drawn view too.
namespace uht::criterion::cull {

// The functions [cull] frustum_job and render_view find.
struct Found {
    std::uintptr_t record;
    std::uintptr_t view;
};

// Finds them in the game's executable image, read as `runs`
// (game_image::Copy), without hooking anything, so a profile that leads
// nowhere leaves the game as it was. Throws std::runtime_error when either
// does not lead to exactly one function.
Found Find(const profile::Cull& cull, const std::vector<scan::Run>& runs);

// Hooks what Find found. Throws std::runtime_error when a hook does not go in.
void Install(const profile::Cull& cull, const Found& found);

// The render thread's latest drawn view, for the game thread's next cull:
// `h` takes a point from the game's view to the drawn one (row-vector), and
// a, b are the main camera's depth constants. `on` false leaves the game's
// culling as it is.
void Publish(bool on, const float h[16], double a, double b);

#ifdef UHT_DEV_INPUT
// The rig's switch: false culls as the game does.
void SetEnabled(bool enabled);
#endif

}  // namespace uht::criterion::cull
