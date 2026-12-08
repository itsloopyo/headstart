// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::screen {

// The client size of the game's main window (cameraunlock-core os/game_window.h
// FindGameWindow), which the back buffer fills. False while the game has no window or
// it reads as no size. Safe from any thread.
bool GameWindowSize(double& width, double& height);

}  // namespace uht::screen
