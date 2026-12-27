// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::unity {

// The game is quitting, called on its main thread. Unity gives a full screen game's monitor back after it has
// freed what its window procedure sets the screen's DPI on, and Windows sends the window WM_DPICHANGED right then
// if that changes the monitor's DPI: The Forest (Unity 5.6.5) crashed there on every such exit, without HeadStart
// too. From here on Unity's windows on this thread leave that message to Windows. Harmless where the game then
// calls the quit off.
void LeaveDpiToWindows();

}  // namespace uht::unity
