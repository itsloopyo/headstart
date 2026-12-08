// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "pose_applier.h"
#include "profile.h"

// [head]: the player's driver turns neck and head with the tracked head, seen
// from the chase cameras. The turn goes onto the driver rig's model-space bone
// matrices just before the engine builds the skinning matrices from them, and
// comes back off after, so the engine's own pose is what is turned each frame
// and nothing compounds.
namespace uht::bugbear::head {

// The render camera's world position this frame; false when it does not read.
using CameraPosition = bool (*)(float (&out)[3]);

void Install(const DriverRig& rig, const profile::Head& head, std::uintptr_t moduleBase, const uht::view::PoseApplier& applier,
             CameraPosition camera);

}  // namespace uht::bugbear::head
