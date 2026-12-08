// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "draw_view_find.h"
#include "dti.h"
#include "image.h"

// The head's view for what the renderer draws from the camera itself.
//
// The frame is drawn from the view the camera update leaves in the viewport,
// which carries the head. But a unit's draw may ask the camera for its view and
// projection again, and by then the camera is back as the player put it. The
// shadow unit does: it fits the shadow map to the frustum it gets that way, and
// ground outside that frustum is drawn dark (Resident Evil 5, read and seen
// 2026-11-16). So while the render system's update runs, which is when the
// units' draws run, the camera the frame was posed on answers with the view and
// projection it had with the pose on. Asked at any other time it answers as the
// game left it, so the aim and the logic keep the clean camera.
namespace uht::mtf::draw_view {

// Finds the cameras' getters and the render system's update and hooks them.
// What is not found is logged and leaves the renderer with the game's own
// view; a hook that cannot go on throws.
void Install(const image::Image& img, const dti::Registry& reg, const CameraFields& fields, int updateSlot);

// How many cameras a frame may be posed on, one a local player.
inline constexpr int kMostViews = 4;

// The camera's view and projection as it holds them now, kept for the frame's
// rendering as player `view`'s. Called by the camera update with the pose still
// on, and only when the update left the pose as it was handed it.
void Keep(int view, std::uintptr_t camera);

// Player `view`'s frame is drawn from the camera as the game left it.
void Drop(int view);

#ifdef UHT_DEV_INPUT
// The lab's switch: held, the renderer gets the game's own view again.
void DevHold(bool held);
#endif

}  // namespace uht::mtf::draw_view
