// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Each player's HUD in that player's own half of a split window. The game
// draws both HUDs across the whole window, as its co-op has one view.
namespace uht::obscure::hud {

// Detours the HUD draw. MinHook initialised first.
void Install();

}  // namespace uht::obscure::hud
