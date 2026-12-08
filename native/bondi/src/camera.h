// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "config.h"
#include "profile.h"
#include "scan.h"
#include "trackers.h"

// The head pose on the camera L.A. Noire draws its frame from, never on the
// one it plays with. The main loop runs the game update, then the render
// frame, which may push the gameplay camera again and then draws. The engine's
// SetCamera rebuilds the view, projection and culling frustum from a camera's
// world matrix and field of view, so for the length of the render frame the
// engine's camera holds the head-posed copy, and the clean one is put back
// before the frame returns. Aim, shots, AI and physics run in the update and
// never see the pose.
//
// The camera's field of view is widened on a screen wider than 16:9 to keep a
// 16:9 screen's vertical, and drawn at the player's GameFov. The reticle is
// drawn where the clean aim, traced through the level, lands in the drawn view.
namespace uht::bondi::camera {

// Finds SetCamera, the render frame and the camera managers. Throws when any is
// missing: there is no head tracking without them.
void Find(const scan::Image& image);

// `leanOn` is whether the camera sweep was found; without it a lean is not kept
// out of walls and the reticle cannot tell how far away the aim point is.
void Install(uht::view::Trackers& trackers, const profile::Profile& profile, bool sweepFound);

// Why the reticle is not moved, or "" when it is.
std::string ReticleOff();

// The drawn camera's projection, for the backend's picture passes.
struct Projection {
    float scaleX, scaleY, nearPlane, farPlane;
};
// The engine camera's projection as the frame draws it; false before the game
// has a camera. Render thread.
bool DrawnProjection(Projection& out);

}  // namespace uht::bondi::camera
