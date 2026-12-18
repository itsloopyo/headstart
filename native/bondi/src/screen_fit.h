// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

struct IDXGISwapChain;

// The game renders at the resolution it was set to, and the picture is shown
// whole on whatever monitor the window is on: scaled to fit, centred, with any
// space beside it (a 16:9 picture on a 21:9 or 32:9 monitor) filled by the
// same frame enlarged, blurred and dimmed, and cutscene letterbox bars cropped
// away. The game window becomes a borderless one covering the monitor, the
// swap chain's buffer the monitor's size, and the game draws into a texture of
// its own resolution that is composited at Present. The monitor is read again
// as the game runs, so a switch between 16:9 and 32:9 is followed without the
// game changing its resolution.
//
// A game set to run in a window is left in it, as the game draws it.
//
// The fit hands the game that texture when it first asks for its swap chain's
// buffer. A swap chain first seen at Present was made before the hooks were
// in (Headstart attached once the game's window was up), and its buffer is
// the game's: there the game draws into it as before, each frame is copied
// out at Present, and the picture is shown through a swap chain of the fit's
// own on the game's window.
namespace uht::bondi::screen_fit {

// Hooks the swap chain methods the fit needs, from the vtable of a swap chain
// made for the purpose, and the game's own imports of MoveWindow and
// GetCursorPos. Throws with what could not be hooked.
void Start(void** swapChainVtable);

// Composites the game's frame onto the shown swap chain's buffer, when it is
// fitted. Called from the Present hook before the frame is presented; returns
// the swap chain to present, `swapChain` itself unless the fit shows the
// frame through its own.
IDXGISwapChain* Present(IDXGISwapChain* swapChain, unsigned flags);

}  // namespace uht::bondi::screen_fit
