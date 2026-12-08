// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "id_path.h"
#include "pose_applier.h"

// The sights rig: the function that builds the first-person origin the eye
// and the weapon both come from takes the player as its one argument, and
// after it returns the origin is moved by the lean the applier hands the rig,
// so leaning while aiming carries the gun with the eye
// (wolfenstein-the-new-order-headtracking src/rig_hook.cpp).
namespace uht::idt::rig {

struct Setup {
    std::uintptr_t function = 0;
    BoundPath origin;                 // read from the function's argument
    std::optional<BoundPath> onlyWhile;  // read from the function's argument
    double onlyWhileEquals = 0;
};

// Hooks the function and turns the applier's rig on. Throws when the hook
// cannot be made.
void Install(Setup setup, view::PoseApplier& applier, double cmPerUnit);

}  // namespace uht::idt::rig
