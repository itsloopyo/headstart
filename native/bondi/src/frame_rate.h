// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "scan.h"

// L.A. Noire steps in whole ticks of 1 / 59.94 s, two a frame, and holds each
// frame until a step's worth of real time has passed: 30 frames per second.
// Unlocked, the pacing gate is passed every loop and each step is the frame's
// real time, so the game runs as fast as it draws, up to the display's refresh
// rate (at most the profile's [frame_rate] max), at its normal speed.
namespace uht::bondi::frame_rate {

// Finds the frame clock and hooks it. Changes nothing until Set asks for it.
// Throws with what was missing or matched more than once.
void Start(const scan::Image& image, int maxFps);

// The unlock on or off; the main loop takes it up on its next frame. Any thread.
void Set(bool unlocked);

#ifdef UHT_DEV_INPUT
// Counts a presented frame and the sync interval it asked for, for the dev
// build's frame-rate stats.
void NotePresent(unsigned syncInterval);
#endif

}  // namespace uht::bondi::frame_rate
