// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include <cameraunlock/camera/lean_line_sweep.h>

#include "aim_marker_overlay.h"
#include "pose_applier.h"
#include "zoe.h"

// The world query behind the lean clamp: a sphere swept out of line casts
// (core's LineSweepQuery), each cast the game's own segment query on the level's
// collision world, the one a gun's shot is traced through (CItGun's fire asks
// it for the wall the bullet strikes).
namespace uht::obscure::lean {

// `radiusCm` is the profile's [collision] radius_cm.
void Init(double radiusCm);

// Game thread, while a level is loaded. The query answers "could not run"
// while the game has no collision world.
uht::view::LeanQuery Query();

// The same segment query as a line cast for the free look marker: what the
// clean aim hits. Game thread.
uht::view::AimCast Aim();

// How far from `from` the segment to `to` (game frame, game units) first meets
// the level; nothing when it meets nothing or there is no collision world.
// Game thread.
std::optional<double> FirstHit(const V3& from, const V3& to);

}  // namespace uht::obscure::lean
