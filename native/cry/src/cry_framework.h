// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "cry_code.h"
#include "cry_game.h"
#include "cry_value.h"

// CryAction's game framework (cry_game.h Framework), found from the engine's
// own task names, and what is read through it: the engine values `paused`,
// `cutscene` and `dead`, and the player's look IK. Each is nothing, with `why`
// set, when its rule does not find exactly one.
namespace uht::cry {

std::optional<Framework> FindFramework(const Module& m, std::string& why);
std::optional<value::Chain> FindPaused(const Module& m, const Framework& f, std::string& why);
std::optional<value::Chain> FindCutscene(const Module& m, const Framework& f, std::string& why);
std::optional<value::Chain> FindDead(const Module& m, const Framework& f, std::string& why);
std::optional<LookIk> FindLookIk(const Module& m, const Framework& f, std::string& why);

}  // namespace uht::cry
