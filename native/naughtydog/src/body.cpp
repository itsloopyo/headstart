// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cstring>
#include <mutex>

#include <cameraunlock/logging/file_log.h>

#include "view_state.h"

namespace uht::nd::view {
namespace {

namespace log = ::cameraunlock::logging;

// The frame's pose writes the heading every frame it runs. One older than this was written by a pose that has
// stopped running, and is not handed on.
constexpr double kFacingFreshMs = 250;

}  // namespace

// A view looking almost straight up or down has no heading of its own, and the body keeps the last one it was
// given rather than turning to the way the player moves.
void SetBodyFacing(bool fromEye, const Camera& clean) {
    float heading[4];
    const bool has = fromEye && LevelHeading(clean.dir, heading);
    std::lock_guard<std::mutex> lock(g->facingLock);
    const bool set = fromEye && (has || g->facingSet);
    if (set != g->facingSet) log::Line(set ? "body: faces the view's heading" : "body: left to the game's own facing");
    g->facingSet = set;
    g->facingAtMs = NowMs();
    if (has) std::memcpy(g->facing, heading, sizeof(heading));
}

// The step is handed the view's heading only where the game handed it none: a caller that has a facing of its own
// keeps it. The step still lets a script's forced direction replace whichever it was handed. The game's step is
// called last and its answer returned as it came.
void* __fastcall MoveFacing(void* controller, void* a, float b, const float* facing) {
    alignas(16) float heading[4];
    if (!facing) {
        std::lock_guard<std::mutex> lock(g->facingLock);
        if (g->facingSet && NowMs() - g->facingAtMs < kFacingFreshMs) {
            std::memcpy(heading, g->facing, sizeof(heading));
            facing = heading;
        }
    }
    return g->moveFacing(controller, a, b, facing);
}

}  // namespace uht::nd::view
