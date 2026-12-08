// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "discover.h"

// First person's hidden head, kept out of the eye's view only.
//
// Every pass that draws a character, its shadows as well as the view, skins
// it from the frame's one GPU buffer of skin matrices (discover.h Palette),
// so folding the head in the bones would take it out of the shadow too.
// Instead, where a pass with a colour render target bound binds that buffer,
// a buffer of our own is bound in its place, filled first in the same command
// stream with the game's skin matrices and the head's folded to a point.
// Passes that draw depth alone, the shadow maps, keep the game's. In rig run
// plague-s5 (2026-11-24) the view's G-buffer pass bound six render targets
// and a forward pass one, while the shadow cascades bound only a 2048x2048
// depth array; with the character's buffer swapped for zeros in the colour
// passes she left the view and her shadow stayed.
namespace uht::asobo::head_hide {

// Hooks the Direct3D 11 calls it needs, from the device that made the skin
// matrices' buffer `buffer` (an ID3D11Buffer*). Throws when a call cannot be
// hooked or our buffer cannot be made.
void Install(const found::Palette& palette, void* buffer);

// What the frame being set up hides, from its draw setup: the skeleton whose
// head is folded (0 for none), the skeleton slots of the bones to fold and
// the place in the skeleton's model space they fold to.
void Set(std::uintptr_t skeleton, const std::vector<std::uint32_t>& slots, const std::array<float, 3>& place);

}  // namespace uht::asobo::head_hide
