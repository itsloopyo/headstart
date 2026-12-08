// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "discover.h"

namespace uht::odyssey::view {

// What the client's input class `inputClass` (nothing with no client) holds
// the pose and first person off for this frame, "" for nothing. A
// conversation is not here: the game plays its cutscenes as conversations,
// through the same input class, and the view holds the pose for one only
// while CutsceneTracking is off; it never holds first person.
std::string HeldBy(const std::optional<int>& inputClass, const found::InputClasses& classes);

}  // namespace uht::odyssey::view
