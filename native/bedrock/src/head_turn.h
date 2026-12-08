// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discovery/entity_access.h"

namespace uht::bedrock::head {

// Turns the local player's head by the tracked yaw, on top of the aim yaw:
// ActorHeadRotationComponent's head yaw becomes the aim yaw plus the tracked
// yaw. The aim, ActorRotationComponent, is never written. It is the head yaw
// the third person model draws, and the one the game sends the server in
// PlayerAuthInputPacket's mYHeadRot. Pitch has no such channel: the model
// draws its head pitch from the aim.
void Init(const discovery::EntityAccess& access);

// `self` is the LevelRendererPlayer the camera hook was handed. Render thread.
void Turn(void* self, float yawDegrees);

}  // namespace uht::bedrock::head
