// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "basis.h"
#include "discovery.h"
#include "eyes_discovery.h"
#include "sight.h"

// 3D and VR in RoadCraft. The engine draws a frame from a list of views, and is given a second full one: the player's from
// where the other eye is. Both are of one moment, as the game has moved on by then and nothing moves in the second. The HUD
// is drawn once, over nothing. Nothing of the game is hooked for it until the player has 3D or VR on.
namespace uht::saber::gs::eyes {

// Where a player inside the game has their head by the headset's last pose, for a camera that the game set to `clean`.
// Nothing while the game is not drawn for a headset. Any thread.
std::optional<basis::Basis> HeadFrom(const basis::Basis& clean);

// Once per process. With no `sight` the HUD's marks stay where a flat screen has them.
void Install(const DiscoveryResult& camera, const EyesCode& code, const SightCode& sight, std::uintptr_t moduleBase, const std::wstring& settingsFile);

}  // namespace uht::saber::gs::eyes
