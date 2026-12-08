// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// First person's hold on the firearm strafe: while the view is drawn from the
// eyes, the player's body takes the heading the strafe aims it at (the
// camera's) at once, rather than turning to it at the game's turn rate.
namespace uht::titanium::strafe {

void Install(const found::Strafe& strafe, const found::Player& player);
// Any thread.
void Hold(bool on);

}  // namespace uht::titanium::strafe
