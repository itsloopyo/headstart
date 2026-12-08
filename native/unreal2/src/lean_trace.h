// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "pose_applier.h"

// [collision]: a lean is kept out of the walls by the game's own Actor.Trace,
// run on the player's pawn from the clean eye.
namespace uht::ue2::lean_trace {

// This frame's query, traced from `pawn`. Throws when the pawn's class has no
// Trace the lean can be traced with.
view::LeanQuery From(std::uintptr_t pawn);

}  // namespace uht::ue2::lean_trace
