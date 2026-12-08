// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"
#include "pose_applier.h"

// The game's world trace (discover.h Trace) as the lean clamp's query: a
// sphere swept out of line traces with the player's own collision ignored,
// the way the engine's own camera collision traces
// (deus-ex-human-revolution-headtracking src/lean_trace.cpp). The player it
// ignores is the one the camera manager's update fetches (player.h). Runs on
// the game thread, from the
// camera manager's update.
namespace uht::cdc::lean {

// The query, keeping the eye `radiusCm` off whatever the trace hits, read
// out of a record laid out as `hit`.
uht::view::LeanQuery Query(const found::Trace& trace, const found::Hit& hit, const found::Player& player, double radiusCm);

// The radius the next queries sweep, cm.
void SetRadius(double radiusCm);

// The w the game keeps in the eye's position row, which the trace reads as a
// whole vec4 with the start and end points.
void SetEyeW(float w);

}  // namespace uht::cdc::lean
