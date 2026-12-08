// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "config.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what the Dark Engine draws, never on the camera it plays
// with. The render client draws the world from the player's camera once a
// frame; for the length of that call the camera holds the head-posed eye and
// angles, and the clean ones are back before anything else reads it. The
// portal cull, the cell the view starts in and every object drawn all read
// the camera inside the call, so they see what is drawn. The frob pick is
// scored inside the call too, against a point on the screen, and for the
// posed render that point is where the clean aim shows on it.
namespace uht::dark::view {

// `lean` keeps a lean out of the level's solid; a null query leaves it as the
// tracker asks. `gameDir` is the game's folder, for its NewDark settings.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile,
             const uht::view::LeanQuery& lean, const std::wstring& gameDir);

// Why the crosshair is not moved: its overlay, or the cell lookup the aim is
// traced with, was not found. "" when it is moved.
std::string CrosshairOff();

}  // namespace uht::dark::view
