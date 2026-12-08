// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "cry_game.h"
#include <cameraunlock/memory/memory_view.h>

// Turns the player character's head with the tracked head, through the
// engine's own look IK. The game already runs a CPoseBlenderLook on the player
// with a target of its own; this hands it ours instead, a point `distanceM`
// down the tracked view from the eye, just before the blender's Prepare reads
// it. Only the target is set: setting the state or the layer as well stopped
// the game's look IK (Prepare returned false, blend 0), where the target alone
// moved Henry's head bone from 90 to 122 degrees of yaw (KCD1 probe,
// 2026-11-02).
//
// The blender is the object `look.chain` leads to, when its vtable holds the
// class's Prepare and SetTarget (cry_game.h). Prepare is shared by every look
// blender in the world, so only the player's own is given the target.
namespace uht::cryhead {

void Install(std::uintptr_t moduleBase, const cameraunlock::memory::ModuleMap& module, const cry::LookIk& look, float distanceM);

// From ISystem::Render on the game thread: the frame's clean camera and the one
// drawn through the head, or null when the pose was held off, which hands the
// head back to the game.
void Update(const float clean[12], const float* tracked);

}  // namespace uht::cryhead
