// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "scan.h"

// L.A. Noire offers only display modes whose shape is one of seven aspect
// ratios (4:3, 5:4, 3:2, 16:10, 5:3, 16:9, 17:9) and puts any other saved
// resolution back to 1280x720. This lets the shape of every monitor attached
// when it runs through as well, so a 21:9 or 32:9 display can run at its own
// resolution.
namespace uht::bondi::display_modes {

// Finds the filter and widens it. Throws with what did not match.
void Start(const scan::Image& image);

}  // namespace uht::bondi::display_modes
