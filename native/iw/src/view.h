// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "config.h"
#include "discover.h"
#include "iw_math.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the scene the renderer draws.
//
// The client game builds its refdef (the view's origin and axes, and the
// tangents of half the FOV) from the player's look, and its draw of the 3D
// view hands that refdef to R_RenderScene, which culls and draws from it.
// Around that draw the refdef carries the posed view; before it and after it
// the clean one, so the aim, the weapon's fire, the HUD's own reads and the
// game's logic never see the head.
namespace uht::iw::view {

struct Setup {
    found::Scene scene;
    std::optional<found::Dvar> paused, fov;
    std::optional<found::Sights> sights;
    std::optional<found::Life> life;
    std::optional<found::Trace> trace;
    uht::view::LeanQuery lean;
    bool marker = false;
#ifndef _WIN64
    // The HUD's draw, when the frame calls it straight before the 3D view's:
    // the pose is worked out as it starts, and the 3D view is drawn with it.
    std::optional<std::uintptr_t> hudDraw;
#endif
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// The view drawn from `clean` (this frame's refdef) with the frame's pose,
// or nothing while none is applied. Game thread.
std::optional<View> Drawn(const View& clean);

// The refdef's clean view and the tangents of half its FOV, horizontal and
// vertical, or nothing when it holds no view.
struct Clean {
    View view;
    double tanX = 0, tanY = 0;
};
std::optional<Clean> ReadClean();

}  // namespace uht::iw::view
