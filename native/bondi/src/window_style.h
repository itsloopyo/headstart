// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

namespace uht::bondi {

// L.A. Noire picks its window's style once, when it makes the window: 0xCA0000
// (a title bar, a system menu and a minimise box) when it runs in a window, by
// its Fullscreen setting or -windowed, and WS_POPUP when it has the screen
// (0x9f15c2 in the Steam exe, file version 2675.1). Its swap chain does not
// tell the two apart: it is made windowed and put in full screen afterwards.
inline bool RunsInAWindow(LONG style) { return (style & WS_CAPTION) == WS_CAPTION; }

}  // namespace uht::bondi
