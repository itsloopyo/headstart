// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// First person's hold on the chase camera: while the view is drawn from the
// eyes, the camera turns only by the mouse or the stick. Its swing round
// behind a running player, its look-ahead angles and its turn away from walls
// are held off one update at a time, so with first person off the camera is
// the game's own again from the next update.
namespace uht::titanium::chase {

void Install(const found::Chase& chase);
// Any thread.
void Hold(bool on);

}  // namespace uht::titanium::chase
