// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "entities.h"
#include "image.h"
#include "interfaces.h"
#include "view_types.h"

// The flashlight follows the head: the game aims it along the player's eye
// (the clean aim), and the head's turn times `multiplier` is laid on top of
// that, with the lean moving it along with the eye. Where every player's
// flashlight goes through UpdateLight (Left 4 Dead 2), only the ones whose
// entIndex is a local player's are turned; the others are drawn as the game
// aims them. Where the effect holds its owner instead (Garry's Mod), the same
// is read from the effect. In split screen each local player's follows that
// player's own head.
namespace uht::source {

void InstallFlashlight(const Flashlight& light, const Image& client, const EngineClient& engine, double multiplier);

// After InstallFlashlight: the light a local player's turned UpdateLight makes
// is set back from the eye along the drawn view rather than along its own beam
// (FindFlashlightShadow, LightOnViewAxis). Throws when the shadow manager's
// methods cannot be detoured.
void InstallFlashlightShadow(const FlashlightShadow& shadow, const Image& client);

// INFRA's own flashlight: its update (FindHeldFlashlight) is handed the
// light's position and orientation; the orientation is turned with the head
// `multiplier` times as far and the position moved with the lean. INFRA is
// single player, so the one light it updates is the player's.
#ifndef _WIN64
void InstallHeldFlashlight(Va update, const Image& client, double multiplier);
#endif

// Black Mesa's deferred flashlight: its UpdateFlashlight (FindDeferredFlashlight)
// is handed the local player's eye and view axes, turned with the head and
// moved with the lean, when the player it is handed is the local one.
void InstallDeferredFlashlight(Va updateFlashlight, const Image& client, const EngineClient& engine, const Entities& entities,
                               double multiplier);

// Once every Install the backend asked for has gone in: until then each hooked
// update leaves the light where the game aims it.
void FlashlightsLive();

}  // namespace uht::source
