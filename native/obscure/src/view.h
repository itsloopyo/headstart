// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "config.h"
#include "look.h"
#include "pose.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the world camera: put on as the level's Render starts, after
// the game's SetCamera has built and pushed the clean view, and taken off as
// soon as the level is drawn, before anything the game runs next reads the
// camera. With two players in first person the level is drawn once per player,
// each on its half of the window.
namespace uht::obscure::view {

// `lean` keeps a lean out of walls; a null query leaves it as the tracker asks.
// The profile's [zoom], [position] and [view] yaw_mode go to every player's view.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile,
             const uht::view::LeanQuery& lean);
// Between the game's own camera and the view from the players' eyes. Any thread.
void ToggleFirstPerson();

// Whether first person is switched on: false from the moment it is switched
// off, while the camera swoops back. Any thread.
bool FirstPersonWanted();

// Player `player`'s (0 or 1) own look while the view is in its head, else
// nothing. The game thread.
std::optional<look::Look> FirstPersonLook(int player);
// The eye that look is from, game units. The game thread.
std::optional<V3> FirstPersonEye(int player);
// The head pose the last frame put on player `player`'s view; false when none,
// and for player two whenever the window is not split. Any thread.
bool HeadPose(int player, pose::HeadPose& out);

}  // namespace uht::obscure::view
