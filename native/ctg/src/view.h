// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discover.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the CTG engine's render camera.
//
// Each frame the game copies its camera block into the render library's
// camera (discover.h RenderCamera) and builds the frame's matrices from that.
// The backend puts the head pose on the render camera straight after the copy
// and before the matrices are built, so the frame is drawn and culled from the
// posed view. The camera block, which the game plays and aims by, is never
// written, and the next frame's copy starts from it clean again.
namespace uht::ctg::view {

// Also holds the pose off while the game is paused, a cinematic plays or photo
// mode is up, as the game's own UI script functions read them.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const found::Found& found);

// After Install: moves the game's crosshair onto where the shot lands in the drawn view
// (reticle.h), through the game's own offset for it, from the game state's frame. Throws
// when the frame cannot be hooked.
void InstallReticle(const found::Reticle& reticle, const uht::profile::ReticleShared& placed);

}  // namespace uht::ctg::view
