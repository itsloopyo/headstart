// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "config.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what The Witness draws, never on the camera it plays with.
// Each frame the main loop runs the simulation, the camera setup (which
// pushes the camera into the render cameras and the frame's camera state) and
// the refresh of the render camera, which builds its screen-ray basis from the
// clean camera and then picks and traces puzzles through it. Once the refresh
// is done, the camera is set to the head-posed view, the setup is run again so
// the render cameras (and so the cull and everything drawn) take it, and the
// camera is put back. Before the next simulation the setup is run once more
// on the clean camera, so the simulation never reads the posed one. The HUD's
// reticle, 2D cursor and the focus circle round it are drawn where the clean
// view's point shows on the drawn screen (the-witness-headtracking
// src/camera/camera_hook.cpp, whose frame this follows).
namespace uht::thekla::view {

// `lean` keeps a lean out of the world; a null query leaves it as the tracker asks.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const uht::view::LeanQuery& lean);

// Why the HUD's reticle, cursor and focus circle are not moved: the HUD's
// draws, or the engine's ray the aim is traced with while leaning, were not
// found. "" when they are moved.
std::string CrosshairOff();

}  // namespace uht::thekla::view
