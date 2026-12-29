// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "creation_code.h"
#include "creation_discovery.h"
#include "creation_profile.h"

namespace uht::creation::menus {

// Watches the [[menu]] classes open and close through their virtuals in the
// slots `stack` names. `onFreeze` runs, on the thread opening it, as a menu
// that freezes opens.
void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<profile::Menu>& menus, const code::MenuStack& stack,
             void (*onFreeze)(const char* menu));

// Why a watched menu holds the pose off, or nothing. A stock_sights menu
// never holds it.
std::string HeldBy();

// Whether a menu that freezes the game is up. Any thread.
bool Frozen();

// The reason of a stock_sights menu that is up, or nothing. Any thread.
std::string_view StockSights();

}  // namespace uht::creation::menus
