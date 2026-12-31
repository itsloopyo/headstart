// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "pose_applier.h"
#include "profile.h"

// The lean kept out of walls through the game's own spatial queries, which are
// made on the main thread. The pose's Compute (view::Tick, on the frame tick)
// asks, Cast casts what was asked later in the same tick, and the next
// Compute takes the answer: a frame behind.
namespace uht::red::lean {

// The query the pose asks through: an empty one when the profile turns
// collision off.
uht::view::LeanQuery Query(const profile::Profile& profile);
// The same for how much higher the player has their eyes, which has its answer in the same frame.
uht::view::LeanQuery RestQuery(const profile::Profile& profile);

// The frame tick's share: casts what the pose asked this tick. After the first
// cast that fails the lean is no longer kept out of walls. Main thread.
void Cast();

// How far an eye is to the side of what leans, which is kept out of walls as well. Main thread.
void SetAside(double cm);
// How far off the wall itself was that RestQuery met last. Main thread.
double RestMetCm();

}  // namespace uht::red::lean
