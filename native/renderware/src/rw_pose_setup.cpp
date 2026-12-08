// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_pose_setup.h"

#include "rw_lean.h"

namespace uht::rw {

std::unique_ptr<uht::view::PoseApplier> StartPose(uht::view::Trackers& trackers, const Config& config, const profile::Profile& p,
                                                  double cmPerUnit, bool zoom) {
    auto applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    applier->SetZoomCompensation(zoom);
    if (p.zoomBaseDeg > 0) applier->SetZoomBase(p.zoomBaseDeg, "the profile's base_deg");
    applier->SetHorizonLean(p.position.horizon);
    lean::Install(p, cmPerUnit);
    if (p.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*p.worldSpaceYaw);
    else uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    return applier;
}

}  // namespace uht::rw
