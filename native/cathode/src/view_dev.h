// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#ifdef UHT_DEV_INPUT

#include <cstdint>

#include "cathode_math.h"
#include "discover.h"

// Dev-only probes of the camera, for finding state in the game; a release
// build compiles none of it.
namespace uht::cathode::view::dev {

// The fields round the camera choice that may say aiming, the motion
// tracker, a locker or a cutscene, logged when they change.
void Watch(std::uintptr_t manager, std::uintptr_t entity, double fovDeg);

// CathodeProbe.txt beside the DLL: the next publish logs the manager and both
// of the player's cameras as hex, tagged with the file's first line, and
// deletes the file. For finding state by diffing.
void LogIfAsked(std::uintptr_t manager);

// Which layers stop the ray from `from` to `to`, to pick the one the shot uses.
void ProbeLayers(const found::Raycast& raycast, const V3& from, const V3& to);

}  // namespace uht::cathode::view::dev

#endif
