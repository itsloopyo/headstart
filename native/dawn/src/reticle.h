// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// The HUD's crosshair kept where the game's aim shows in the head-posed view.
// Each time ZUIElement_Reticle's update runs (discover.h Reticle) the clip
// holding the crosshair is moved off its own place by where the clean aim
// lands in the last frame drawn with the head pose (view.h AimOffset), and
// put back on its place while no pose is drawn. How far that is in the clip's
// own terms is read off the game each update (dawn_math.h CrosshairShift):
// the HUD movie's viewport and visible stage, and where localToGlobal puts
// steps of the clip on the stage, with the camera's projection.
namespace uht::dawn::reticle {

// `image` is the game's loaded image.
void Install(const found::Image& image, const found::Reticle& reticle);

// Whether Install put the update's hook in. Any thread.
bool Hooked();

// GetTickCount64 at the crosshair update's last run, 0 before the first. The
// update runs each frame the HUD is up and not in the main menu. Any thread.
unsigned long long LastUpdateMs();

}  // namespace uht::dawn::reticle
