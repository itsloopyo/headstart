// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "frame.h"
#include "scene_frame.h"

// The kinds of [reticle], one file each, behind reticle.h.
namespace uht::ue2::reticle {

// How far out along the clean aim the crosshair is put, in Unreal units.
double AimReach();
// A Canvas's ClipX and ClipY. Throws when its class declares neither.
void CanvasSize(std::uintptr_t canvas, float& width, float& height);

namespace window {
void Install(std::uintptr_t configureChild);
void Rest();
void Place(const PosedView& view);
}  // namespace window

namespace material {
void Install(std::uintptr_t canvasDrawTile);
void Rest();
void Keep(const PosedView& view);
}  // namespace material

// Moved by calls of the movie's own set_variable, so nothing is detoured.
namespace flash {
void Start(std::uintptr_t setVariable);
// `picture` is the half-field tangents the frame is drawn with, read from its two-FOV scene node.
void Place(const PosedView& view, const scene::Tangents& picture);
// The clip back where the movie places it, when Place last left it elsewhere.
void PutBack();
void LevelChanged();
#ifdef UHT_DEV_INPUT
std::uintptr_t SetVariable();
#endif
}  // namespace flash

}  // namespace uht::ue2::reticle
