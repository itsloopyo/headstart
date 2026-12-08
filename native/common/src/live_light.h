// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::view {

// The player's LightMultiplier: how far a carried light turns for the head's
// turn. Trackers sets it from the config at load and after every edit; a backend
// reads it each frame it turns a light, so a drag of the setting in Headstart shows
// at once. Any thread.
void SetLightMultiplier(float multiplier);
float LightMultiplier();

}  // namespace uht::view
