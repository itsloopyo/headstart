// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "profile.h"
#include "trackers.h"

// The combine engine's main camera. MudRunner (Direct3D 9) builds its views
// with d3dx9_43!D3DXMatrixLookAtLH: the pose goes into the matrix the call has
// just written, and the caller then marks the camera's inverse and
// view-projection stale. SnowRunner (Direct3D 11) sets them through the
// camera's own look-at setter: the pose goes into the eye, target and up it is
// given, and its perspective setter takes the player's GameFov. Either way,
// culling and the HUD rebuild from the tracked view, and nothing is restored:
// the camera rebuilds the whole matrix from its own state every frame.
namespace uht::saber::combine {

// Hooks what `found` names. Throws naming what failed.
void Install(const Discovery& found, std::uintptr_t moduleBase, const profile::Profile& profile,
             view::Trackers& trackers);

// The main combine::CAMERA, read through SPIN_TIRES on each call, so it is
// null while there is no game and never a camera a level has freed. Null until
// a camera view shows which SPIN_TIRES member holds it.
std::uint8_t* MainCamera();

}  // namespace uht::saber::combine
