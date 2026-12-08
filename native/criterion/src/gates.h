// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "image_scan.h"
#include "profile.h"

// The game's own state that holds the pose off, read through the profile's
// [gates] and [values.*].
namespace uht::criterion::gates {

// Finds every value the profile names in the game's executable image, read
// as `runs` (game_image::Copy), and logs where. A value that holds the pose
// off and is not found holds it for good; a logged-only one is left out.
void Install(const profile::Profile& profile, const std::vector<scan::Run>& runs);

// Whether the profile has a value that holds the pose off, found or not.
bool AnyHolds();

// Why the pose is held for good, a value that holds it not being found; empty when every one was.
std::string Unfound();

// What holds the pose off now (empty when nothing does). Logs each change of
// what holds it, and in the dev build every change of every value read.
std::string HeldBy();

}  // namespace uht::criterion::gates
