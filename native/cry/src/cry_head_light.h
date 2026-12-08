// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "cry_game.h"

// Turns a head-mounted light (Prey's flashlight) by the head, LightMultiplier
// times as far (read each frame, so an edit to the setting lands at once), so the beam lands on what the player turned to look at. The
// beam is an entity whose transform is the beam: a child of the player with a
// light component on it. The component is handed over live only through a
// setter discovery finds; the entity is turned through IEntity::SetPosRotScale,
// the one way the engine notices a transform change (writing the quaternion by
// hand is read back and never drawn). The turn goes in during the update, at
// SetViewCamera: written at the top of Render it lights the room unturned,
// because the light's render parameters are built by then
// (prey-headtracking src/PreyHeadTracking/utility/Flashlight.hpp).
namespace uht::crylight {

void Install(std::uintptr_t moduleBase, const cry::HeadLight& light);

// At SetViewCamera, with the clean camera just set and the clean and tracked
// cameras of the last frame drawn through the head (null when none was).
void Apply(const float clean[12], const float* lastClean, const float* lastTracked);

// Once the frame is drawn: the game's own beam rotation goes back.
void Restore();

}  // namespace uht::crylight
