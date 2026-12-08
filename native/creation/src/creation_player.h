// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "creation_discovery.h"

// The one PlayerCharacter, which [[follow]] and [head] start from. It may not
// exist before a save loads, so it is looked for off the game's threads until
// it is found.
namespace uht::creation::player {

// Starts the search once; later calls do nothing. Throws when the module has
// no PlayerCharacter vtable.
void Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map);

// The player, 0 until it is found and while its global holds none.
std::uintptr_t Current();

}  // namespace uht::creation::player
