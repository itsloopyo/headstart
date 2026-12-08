// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "cry_discovery.h"
#include "cry_profile.h"
#include "pose_applier.h"

// The first-person body hung off the eye turns with the head (Prey's space
// suit in its exterior sections). Prey draws the suit, its collar and the item
// in the hands as one camera-space render node; left alone it stays facing
// where the character faces, so a head turn looks across the inside of the
// suit. While the node's origin hangs close below the eye (the suit, not the
// body on foot, whose gun would leave the crosshair) the entity render is
// handed the node's offset and the entity's world matrix turned by the head,
// and both are put back after it. While the body turns, the applier turns yaw
// about the view's own up: floating in the suit there is no up to keep level.
// After prey-headtracking src/PreyHeadTracking/mods/CryEngineCamera.cpp
// EntityRenderDetour and WearingSpaceSuit.
namespace uht::crybody {

void Install(const cry::CameraSpaceBody& body, const cry::profile::BodyTurn& turn, view::PoseApplier& applier,
             std::uintptr_t moduleBase);

// The cameras the frame is drawn through, from the moment the head pose is in
// the view camera; PoseOut when it comes out.
void PoseIn(const float clean[12], const float tracked[12]);
void PoseOut();

}  // namespace uht::crybody
