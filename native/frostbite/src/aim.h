// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// Whether the player's gun is raised (discover.h Aim), read off their character each frame.
namespace uht::frostbite::aim {

// After player::Install.
void Install(const found::Aim& aim);
bool Installed();

// False with the gun lowered, with nothing held, and when the character does not read. Called under the view's lock only.
bool Raised();

}  // namespace uht::frostbite::aim
