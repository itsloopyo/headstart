// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "bondi_math.h"
#include "scan.h"

// First person for Cole on foot. The view sits at his eye with the game's own
// camera turning it, so the mouse turns it as it always does; the game camera's
// swing round the player is switched off, so only the mouse turns it. His head,
// face and hat are left out of the main view and kept in his shadow. The
// controls are a modern shooter's: the game's strafe controller map and its
// strafing animation group move him to the view's left, right and back, and
// his body is turned to face the view every frame his on-foot movement owns
// him. All of it is given back whenever the game's camera is not the walking
// one, and when first person is switched off.
namespace uht::bondi::first_person {

// Finds the player's eye, body, draw, controller map, animation groups and the
// camera's swing, and hooks them. Throws when any is missing.
void Start(const scan::Image& image);

// FirstPersonKey.
void Toggle();

// Each render frame, before the head pose: `game` is the game's camera and
// `fovDeg` its field of view, `heldBy` the class of the game's camera when it
// is not the walking one, else null. True with `out` set when the view is at
// the eye or on its way there or back.
bool Frame(const Transform& game, double fovDeg, const char* heldBy, Transform& out);

// Whether the frame's view is at or near the eye, for the near plane.
bool Close();

}  // namespace uht::bondi::first_person
