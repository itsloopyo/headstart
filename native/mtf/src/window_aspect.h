// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::mtf::view {

// The aspect of the game's window (the largest visible one the process owns,
// looked for again once the one found is gone or hidden), for a camera that
// keeps its aspect behind an accessor (Resident Evil 6's uCamera); false
// while the game has no window with an area.
bool WindowAspect(float& aspect);

}  // namespace uht::mtf::view
