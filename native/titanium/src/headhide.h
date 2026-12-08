// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "discover.h"

// First person hides the player's head and what hangs from it (the hood) the
// way the game's consumes shrink a joint: the named joints and every joint
// below them are scaled to almost nothing in the player's pose as it builds its
// matrices. The rest of the body stays as drawn.
namespace uht::titanium::headhide {

void Install(const found::HeadHide& hide, const found::Player& player, const std::vector<std::string>& joints);

// From the camera's frame, on the game's thread: whether the camera is at or
// close to the eye, so the joints are hidden.
void Hide(bool on);

}  // namespace uht::titanium::headhide
