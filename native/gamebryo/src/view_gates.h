// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "gamebryo_profile.h"

// The profile's [[gate]]s and [ads] aiming test, read off the live game.
namespace uht::gamebryo::view {

// Whether any of `paths` reads true now (one that cannot be read counts false).
bool AnyTruthy(const std::vector<profile::Path>& paths);

// The reason of the first gate of `profile` that holds the pose off now, or
// empty when none does.
std::string HeldBy(const profile::Profile& profile);

// The same for a player who stands inside the game with a VR headset on, who stays there in the menus of [vr] stays_in.
std::string HeldInside(const profile::Profile& profile);

}  // namespace uht::gamebryo::view
