// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/unreal/ue_math.h>

#include "discover.h"
#include "pose.h"

// The player's character turning their neck and head as the tracked head turns, in the third-person view and in its
// shadows and reflections. The turn goes on the character's pose as the game finishes it, once a tick, before the game
// hands it on (discover.h Bones). In first person the bones stay as the game posed them, so the helmet keeps out of
// the eye.
namespace uht::frostbite::character_head {

// After player::Install. Throws when the hook cannot go in.
void Install(std::uintptr_t module, const found::Bones& bones);
bool Installed();

// Once a frame, the pose on the view, or nullptr when none is; `eyeShare` is how far the frame is drawn from the
// character's eye, 0 to 1. Called under the view's lock only.
void Frame(const uht::pose::HeadPose* head, double eyeShare);

// Leaves the bones as the game poses them, until the next Frame. Asks the game nothing.
void Still();

// What takes the turn last put on the head bone off again, in the game's world; no turn at all when the bones are as
// the game posed them.
cameraunlock::unreal::FQuat4d Unturned();

}  // namespace uht::frostbite::character_head
