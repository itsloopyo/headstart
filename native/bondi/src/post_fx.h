// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "profile.h"
#include "scan.h"

// The backend's own passes over the finished scene: ambient occlusion from the
// depth buffer, sharpening, vibrance and contrast, drawn before the game's
// bloom, depth of field, FXAA and HUD. The game's post-processing chain runner
// runs once a frame with the scene's colour and depth targets bound, and the
// passes go in just before it. Direct3D 11 only.
namespace uht::bondi::post_fx {

// Finds the chain runner and hooks it. Throws with what did not match.
void Start(const scan::Image& image, const profile::Post& post);

}  // namespace uht::bondi::post_fx
