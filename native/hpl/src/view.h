// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "config.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what HPL1 and HPL2 draw, never on the camera they play
// with. For the length of cScene::Render (and HPL1's cScene::UpdateRenderList,
// which culls before it) the player's camera holds the head-posed position
// and angles with its rebuild bytes raised, so the view, the frustum it culls
// with and everything drawn follow them; the clean ones go back, with the
// bytes raised again, before the game's next update reads the camera.
// Amnesia's crosshair, drawn at the HUD's centre in cLuxPlayer::DrawHud, and
// Penumbra's, drawn at the player's cursor in cPlayer::OnDraw, are drawn where
// the clean aim shows in the drawn picture instead. The held models a
// [[follow]] names are carried and turned with the head for the same length,
// and those [held] carried names carried unturned (follow.h).
namespace uht::hpl::view {

// Throws when a gate's script function is not one the game registers, or a
// hook cannot be placed.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile);

// Why the crosshair is not moved, or "" when it is.
std::string CrosshairOff();

}  // namespace uht::hpl::view
