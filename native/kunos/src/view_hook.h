// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "pose_applier.h"

// The head pose goes into the camera-to-world transform each driving camera's
// compute method writes into its output, right after the engine computes it,
// so everything drawn from that output sees the tracked eye. The method is
// replaced in each class's vtable, not detoured, as the fleet mod does: the
// slots are the engine's interface and the bodies behind them move with every
// patch. The output is written fresh on every call, so nothing is put back.
// After assetto-corsa-evo-headtracking src/camera_hook.cpp.
namespace uht::kunos::view {

// The most camera classes one profile may name.
inline constexpr std::size_t kMaxCameras = 8;

// Patches every class's slot, or none: a slot that no longer holds what
// discovery read, or a write that fails, puts back the ones already patched
// and throws.
void Install(const Found& found, std::uintptr_t moduleBase, uht::view::Session& session, bool horizonLean);

}  // namespace uht::kunos::view
