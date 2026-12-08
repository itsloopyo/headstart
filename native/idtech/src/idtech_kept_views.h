// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <limits>
#include <optional>

#include "id_frame.h"

// id Tech 5 and later hand the bad FOVs function the frame's own copy of the
// view, and draw from that copy after the function returns, so the tracked
// view is left in it (in DOOM: The Dark Ages, left in idRenderView.r by the
// render function's own copy, and remembered under r for the model matrix
// builder). A view that still holds what was written into it was
// not refreshed by the game, and its clean view is the one remembered.
namespace uht::idtech::kept_views {

struct Kept {
    std::uintptr_t view = 0;
    idt::Vec3 writtenEye, cleanEye;
    idt::Mat3 writtenAxis, cleanAxis;
    // How far ahead of the clean eye, along its forward, the shot lands;
    // infinite where nothing says.
    float aimDepth = std::numeric_limits<float>::infinity();
};
// The clean view of `view` when it still holds a tracked view written into it.
bool KeptClean(std::uintptr_t view, const idt::Vec3& eye, const idt::Mat3& axis, idt::Vec3& cleanEye, idt::Mat3& cleanAxis);

void Keep(std::uintptr_t view, const idt::Vec3& writtenEye, const idt::Mat3& writtenAxis, const idt::Vec3& cleanEye,
          const idt::Mat3& cleanAxis, float aimDepth);

// What was last kept for `view`, whatever it holds now.
std::optional<Kept> KeptOf(std::uintptr_t view);

}  // namespace uht::idtech::kept_views
