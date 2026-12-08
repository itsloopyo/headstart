// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

// The counts the mouse itself reports (raw input), read for a backend that
// turns a view with the mouse whatever the game does with it. Windows' pointer
// speed and acceleration, the edges of the screen and the cursor's position
// have no part in them.
namespace uht::raw_mouse {

struct Counts {
    long x = 0;  // right
    long y = 0;  // down, towards the player on the desk
    long wheel = 0;  // WHEEL_DELTA (120) a notch, positive turned away from the player
};

// Whether a window of the game's has the foreground. The mouse is the game's
// own whenever another window has it.
bool GameHasForeground();

// Starts reading the mouse on a thread of its own. Once; throws when raw input
// cannot be registered.
void Start();

// Reads the raw mouse input Windows sends `window`, the game's own, in place
// of Start for a game that registers raw mouse input itself: raw input goes to
// one window a process, the last to register for it, so the module does not
// take it from the game. Every frame, game thread: when nothing has the raw
// mouse input registered, it is registered for `window`. Throws when the
// window procedure cannot be replaced or the mouse registered.
void ListenOn(HWND window);

// What the mouse has moved, and its wheel turned, since the last call.
Counts Take();

}  // namespace uht::raw_mouse
