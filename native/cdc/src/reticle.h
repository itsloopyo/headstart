// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// The crosshair onto where the shot lands. The reticle is a Scaleform movie of
// its own; after its controller's update the game's own aim cast says how far
// the clean aim reaches, that point is projected through the drawn view, and
// the movie's root is moved by the offset (_root._x, _root._y, in stage
// units). The standalone mod's design, verified in the game:
// deus-ex-human-revolution-headtracking src/reticle_hook.cpp.
namespace uht::cdc::reticle {

void Install(const found::Reticle& reticle, const found::Trace& trace);

}  // namespace uht::cdc::reticle
