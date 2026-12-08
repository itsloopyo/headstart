// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "profile.h"
#include "rtti.h"

// What game.cpp, path_read.cpp and game_cast.cpp share behind game.h. Main
// thread only.
namespace uht::red::game::detail {

// Takes the profile's lean groups for the line casts (game::Init).
void InitCasts(const profile::LeanGroups& lean);

// The local player as cpPlayerSystem `playerSystem` answers, or empty.
rtti::Handle PlayerOf(void* playerSystem);

}  // namespace uht::red::game::detail
