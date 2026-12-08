// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <optional>
#include <string>

#include "cry_code.h"
#include "cry_game.h"
#include "cry_profile.h"
#include "cry_value.h"

// [values] recipe "expansion_state" (cry_profile.h Recipe): each recipe's value
// chain goes into `values` under its name, or why it was not found into
// `missing`. A Warhorse actor expansion that several recipes name is looked
// for once.
namespace uht::cry {

void FindExpansionStates(const Module& m, const std::optional<Framework>& framework,
                         const std::map<std::string, profile::Recipe>& recipes,
                         std::map<std::string, value::Chain>& values, std::map<std::string, std::string>& missing);

}  // namespace uht::cry
