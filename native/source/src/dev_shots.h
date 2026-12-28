// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "engine_trace.h"

namespace uht::source {

// For tests in the running game, never in a player's build. With a file named HeadStartShots.txt in `dir`, each long line that
// the game's server traces from the player's eye along their aim is logged, with where it was launched, where the engine
// says it ended and where that is on the drawn view. A shot is such a line, and so is what the game asks to know what the
// player looks at, so one that repeats is logged once.
void LogShotsIfAsked(const std::wstring& dir, const EngineTrace& trace);

}  // namespace uht::source
