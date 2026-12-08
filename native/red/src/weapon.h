// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// The held weapon on the aim with the head turned while its own zoom differs
// from the world's (aiming down the sights): the player's rig is turned about
// the drawn eye so the weapon pass draws the sights where the world pass draws
// the aim, and the first-person camera turned back by as much so its transform,
// which the view, the aim and the shot read, stays where the game put it. The
// math and why are in weapon_view.h.
namespace uht::red::weapon {

// The frame tick's share, after view::Tick has computed the frame's pose.
// Main thread. Throws when the game lacks what it needs; the caller turns the
// weapon view off then with Off.
void Tick();

// Puts back what this wrote and stops for the rest of the run. Main thread.
void Off();

}  // namespace uht::red::weapon
