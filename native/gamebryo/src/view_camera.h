// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// What the frame's two eyes need of the world camera and the head pose on it (gamebryo_view.cpp).
namespace uht::gamebryo::view {

// Before the frame is drawn: puts the head pose on the world camera, or holds the camera as the game has it where nothing
// tracks or a gate is up, so that an eye can be put aside from it. False where the camera cannot be drawn from.
bool PoseForEyes(std::uint8_t* camera);

// The world camera at an eye, with the head pose's own lens.
void PutEyeAside(std::uint8_t* camera, const float position[3], double unitsRight);

// The world camera at an eye of a headset. `matrix` and `position` are the eye's, `clean` and `cleanEye` the game's own
// camera's, and `edges` the left, right, top and bottom half tangents of its lens.
void PutEyeInside(std::uint8_t* camera, const float clean[9], const float cleanEye[3], const float matrix[9], const float position[3],
                  const float edges[4]);

// The game's own again after those. `position` is as the game left it.
void TakeEyesOff(std::uint8_t* camera, const float clean[9], const float position[3], const float edges[4]);

// How far the head may be from `eye` (shared cm), out of the walls.
cameraunlock::unreal::FVector StandingLean(const cameraunlock::unreal::FVector& eye, const cameraunlock::unreal::FVector& lean);
// The same for headset::Rise.
cameraunlock::unreal::FVector StandingRise(const cameraunlock::unreal::FVector& eye, const cameraunlock::unreal::FVector& rise);

}  // namespace uht::gamebryo::view
