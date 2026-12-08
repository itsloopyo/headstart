// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "volition_math.h"

// First person hides the pieces of the player's character that reach into the head (the face, the hair, a hat or
// helmet, and the base body under the clothes, which carries a bare head) from the camera the frame is drawn from,
// by taking that camera's bits out of the game's own per-view masks (discover.h MultiMesh) for the length of the
// call that hands each piece to the views; the views with bits of their own keep them.
namespace uht::ctg::head_hide {

// Detours the multi-mesh submit. Throws when it cannot.
void Install(const found::MultiMesh& multiMesh);
bool Installed();

// Hides the head pieces of the character whose head bone is at `head` (the render camera's floats) while `on`.
void Set(bool on, const volition::V3& head);

}  // namespace uht::ctg::head_hide
