// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what Black & White draws, never on the camera it thinks
// with. Each time a builder makes the camera, the projection-scaled copy the
// renderer transforms vertices with is rebuilt from the head-posed view; the
// clean view stays where picking, the hand, the creature's sight and every
// other reader of the camera finds it. For the length of the world's draw the
// clean view is swapped for the posed one too, so the particles, shadows and
// markers it projects itself line up with the rest, and a ray cast from the
// screen in the meantime is cast through the clean view.
namespace uht::lionhead::view {

// `lean` keeps a lean off the land; a null query leaves it as the tracker asks.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile,
             const uht::view::LeanQuery& lean);

// Units per centimetre at the zoom the camera is at now: the lean grows as
// the camera pulls back, so it shows the same on screen at every zoom.
double UnitsPerCm();

}  // namespace uht::lionhead::view
