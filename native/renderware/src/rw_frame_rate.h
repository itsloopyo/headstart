// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <functional>
#include <string>

#include "rw_profile.h"

// [frame_rate]: raises the frame rate a game holds itself to (rw_profile.h
// FrameRate) by writing the rate into the game's own limiter.
namespace uht::rw::frame_rate {

// The rate to hold the game to: `wanted` frames per second (a set rate or the
// display's refresh), lowered with `wholeMs` to the nearest rate whose frame
// is a whole number of milliseconds, and never below `gameFps`, the game's own.
inline int Target(int wanted, bool wholeMs, int gameFps) {
    int fps = wanted;
    if (wholeMs)
        while (fps > 1 && 1000 % fps != 0) --fps;
    return fps < gameFps ? gameFps : fps;
}

// A floor on the game's time step at `fps`: the same share of a frame as
// `gameFloor` is at the game's own `gameFps`.
inline double FloorAt(double gameFloor, int gameFps, int fps) { return gameFloor * gameFps / fps; }

// Writes the rate into the game's limiter (and the profile's [frame_rate]
// while_raised constants), then keeps it following the refresh
// of the display `window()` is on (a fullscreen mode change, a move to another
// display). Logs `feature: frame-rate` on or off. Dev builds: a number in
// CameraUnlockFps.txt in `dir` sets the wanted rate while the game runs.
void Start(const profile::Profile& p, std::function<HWND()> window, const std::wstring& dir);

}  // namespace uht::rw::frame_rate
