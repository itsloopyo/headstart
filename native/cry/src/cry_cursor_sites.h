// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "cry_code.h"
#include "cry_game.h"
#include "cry_profile.h"

// The game's own HUD crosshair (cry_game.h HudCursor), found from the element
// names [hud_cursor] gives: the calls that hand the cursor setter one of them
// straight after its lookup, those passing one of the recipe's modes, and the
// renderer getters they place the crosshair at the HUD's centre by.
namespace uht::cry {

std::optional<HudCursor> FindHudCursor(const Module& m, const profile::HudCursorRecipe& recipe, std::string& why);

}  // namespace uht::cry
