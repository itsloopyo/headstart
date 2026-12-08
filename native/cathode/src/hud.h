// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "cathode_math.h"
#include "discover.h"
#include "profile.h"

// The game's own crosshair, moved onto where the clean aim lands. CATHODE
// draws every weapon's reticle (the flamethrower's bracket of corners
// included) in the weaponstuff overlay and the interaction cursor and prompt
// in pickupOverlay; none of their clips can be moved from outside the
// movie, but where each movie is drawn can: the origin of its Scaleform
// viewport (alien-isolation-headtracking's notes, Session 7 "The game's
// interaction prompt - SOLVED" and Session 10 "Every reticle the game draws").
// Everything else those two movies draw moves with it.
namespace uht::cathode::hud {

void Init(const found::Hud& hud, const profile::Hud& recipe);

// Moves each overlay's viewport so its centre lands on `aim` (NDC), or puts
// it back where the game drew it when `aim` is nothing, or when it is one of
// the profile's while_aiming overlays and the sights are not up. Main thread,
// once a frame.
void Update(std::optional<Ndc> aim, bool aiming);

// Width over height of the buffer the first of the overlays was last seen
// drawn into: the size the game renders at, which the window need not be
// (the game stretches its frame into whatever client the window has).
std::optional<double> BufferAspect();

}  // namespace uht::cathode::hud
