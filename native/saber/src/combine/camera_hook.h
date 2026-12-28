// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "basis.h"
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

// SnowRunner: whether the player is in play, in the chase or cab view, as the drive camera has set the view just now. Any
// thread.
bool DriveViewLive();

// The view the drive camera last set, before the head's pose. Nothing before one.
std::optional<basis::Basis> CleanView();

// How far off the point is that the drive camera last looked at, in metres. 0 before one.
float LookedAtAway();

// The camera's own perspective setter, past what the profile makes of it. SnowRunner only.
void SetEdges(std::uint8_t* camera, float verticalFov, float aspect);

// The thread that draws the world, while it does: what that sets on the main camera is for the eye that is drawn. 0 for none.
void DrawnBy(unsigned long thread);

// Before the main camera is given an eye's lens: what it has is remembered as the game's, unless that is known already. The
// game's next update may come while an eye is drawn, and asks its camera for the shape.
void KeepLens(const std::uint8_t* camera);

// The main camera has the game's own lens again, where it had a headset's. False where it did not. Before the world is drawn.
bool PutLensBack(std::uint8_t* camera);

// Whether one of the game's menus is open.
bool MenuOpen();

}  // namespace uht::saber::combine
