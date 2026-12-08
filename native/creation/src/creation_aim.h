// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "creation_code.h"
#include "creation_discovery.h"

namespace uht::creation::aim {

// Detours the crosshair pick at `at` so it is cast along the clean aim.
void InstallPick(std::uintptr_t at);

// Detours the projectile launch so the player's shots are built from the
// clean camera, solving auto-aim again from it first, with the solver picking
// its actor through the clean camera. Without the camera's world to camera
// matrix (`cleanAutoAim` false) the solver picks through the drawn one.
void InstallFire(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const code::Fire& fire, bool cleanAutoAim);

// Detours the activation caster at `at` so a ray cast along the tracked view
// is cast along the clean aim instead.
void InstallActivate(std::uintptr_t at);

}  // namespace uht::creation::aim
