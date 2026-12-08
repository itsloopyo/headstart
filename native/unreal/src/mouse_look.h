// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

// Turning a view with the mouse, for a game whose own mouse moves a cursor
// rather than a camera. The view turns by the raw mouse counts (raw_mouse.h,
// which Start or ListenOn there begins reading). A game that draws its
// crosshair at the cursor gets the cursor held where the shot lands.
namespace uht::mouse_look {

struct Turn {
    double yaw = 0;    // degrees, positive to the right
    double pitch = 0;  // degrees, positive up
};

// What the mouse has moved since the last call, as a turn. `held` false: the
// view does not have the mouse, so nothing turns, the movement is dropped and
// the cursor is the game's to move again. Game thread.
Turn Take(bool held);

// The view lets go of the mouse without taking its movement, for a caller that
// has taken the raw counts itself: the cursor is the game's to move again.
// Game thread.
void LetGo();

// Holds the cursor so a crosshair the game draws at it sits on the point the
// shot lands: `ndcX`/`ndcY` are -1..1 across `window`'s client area, x right
// and y up, and `valid` false when that point is not in the picture (the
// crosshair stays where it last rested). `leadPx` is how far down and right of
// the crosshair's centre the game draws it from the cursor point. Game thread.
void Rest(HWND window, bool valid, double ndcX, double ndcY, double leadPx);

}  // namespace uht::mouse_look
