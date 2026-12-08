// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <memory>

#include "config.h"
#include "pose_applier.h"
#include "rw_profile.h"
#include "trackers.h"

namespace uht::rw {

// What both view paths start the same way: the pose applier on the first
// tracker with zoom compensation (when `zoom`), the profile's base FOV and
// horizon lean, the lean's line test, and the yaw mode (the profile's pin,
// else the config's).
std::unique_ptr<uht::view::PoseApplier> StartPose(uht::view::Trackers& trackers, const Config& config, const profile::Profile& p,
                                                  double cmPerUnit, bool zoom);

}  // namespace uht::rw
