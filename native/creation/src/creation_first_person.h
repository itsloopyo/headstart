// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "creation_discovery.h"

// Fallout 4's first-person pass (first_person_pass.h): after each render
// setup the pass's camera is turned so the held weapon slides across the
// screen with the world as the head turns, whatever FOV the pass is drawn at.
namespace uht::creation::first_person {

// Addresses in the running module (creation_code.h FindFirstPersonPass).
struct Code {
    std::uintptr_t setup = 0;
    std::uintptr_t world = 0;        // the global holding the world's NiCamera
    std::uintptr_t pass = 0;         // the global holding the pass's NiCamera
    std::uintptr_t sameFrustum = 0;  // the byte that hands the pass the world's frustum after the setup
};

// Throws when the detour does not go in. The weapon-view part (aim_hold.h) is
// reported on once the setups show the arms sliding with the world, and off
// while they cannot be turned.
void Install(const Layout& layout, Orientation orientation, const Code& code);

}  // namespace uht::creation::first_person
