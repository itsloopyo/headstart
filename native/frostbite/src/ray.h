// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"
#include "fb_math.h"

// The game's own line cast through its world (discover.h Caster).
namespace uht::frostbite::ray {

struct Hit {
    // False while there is no world to cast through, as while one loads.
    bool cast = false;
    bool hit = false;
    // How far along the line, 0 to 1, and the surface's normal.
    double along = 0;
    V3 normal{};
};

// `module` is the exe's load address.
void Install(std::uintptr_t module, const found::Caster& caster);
bool Installed();

// Whether the game's clock is stopped. A load may be taking the world down then, so nothing is cast: what asks goes on
// with its last answer, which holds while nothing moves.
void Rest(bool resting);
bool Resting();

// What the line from `from` to `to`, in metres, meets first, the player's own body passed by. Called under the view's
// lock only. The cast waits while the game writes to its physics scene.
Hit Cast(const V3& from, const V3& to);

}  // namespace uht::frostbite::ray
