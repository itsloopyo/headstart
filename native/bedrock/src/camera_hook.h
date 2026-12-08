// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discovery/code_resolver.h"
#include "discovery/layout_resolver.h"
#include "pose_applier.h"
#include "profile.h"

namespace uht::bedrock::camera {

// Hooks LevelRendererPlayer::setupCamera and the crosshair renderer.
//
// The pose goes into MinecraftCamera::CameraComponent::mPostViewTransform
// before the game builds its view matrix, and is restored afterwards. That
// slot is applied in view space and is read only by the renderer, so the
// game's aim, raycast and movement never observe head movement - aim
// decoupling needs no save/restore sandwich of its own.
//
// The crosshair is moved to where the clean aim projects into the rotated
// view, so it sits where the mouse is pointing rather than at screen centre.
//
// Throws when the camera hook cannot be placed; the game then runs unmodified.
void Install(const discovery::ResolvedCode& code, const discovery::ResolvedLayout& layout,
             view::PoseApplier& applier, const profile::Profile& gameProfile);

}  // namespace uht::bedrock::camera
