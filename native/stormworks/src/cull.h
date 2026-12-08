// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"

// The renderer culls on the CPU against six planes it builds from its own
// camera before anything reaches the GPU, so a pose put on the shader uniforms
// alone leaves whatever the head turned towards already dropped. The detour
// hands the game's own builder a copy of the camera with the head's turn and
// lean on it, at the FOV the view is drawn at, and leaves the real camera
// untouched: it is what aim, interaction and physics read.
// stormworks-headtracking src/StormworksHeadTracking/frustum_hook.cpp, whose
// A/B captures at head yaw +45 and -45 showed an object at the screen edge
// drawn with it and missing without (its notes "Culling follows the
// head").
namespace uht::stormworks::cull {

// Hooks the builder at `moduleBase` + builder.rva. Throws when MinHook does.
void Install(std::uintptr_t moduleBase, const found::FrustumBuilder& builder);

// This frame's eye-space delta H (a drawn view is H * clean view), or null
// with no pose on, the main camera's aspect and its vertical FOV as the game
// set it and as it is drawn, in degrees. The GL thread, once a frame; the
// renderer culls on a thread of its own.
void Publish(const double* delta, double aspect, double gameVerticalDeg, double drawnVerticalDeg);

}  // namespace uht::stormworks::cull
