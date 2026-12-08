// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>

#include <cameraunlock/effects/follow_turn.h>

#include "breakpoint.h"
#include "discovery.h"
#include "frame.h"

// The multi-tool's torch leads the head by the player's LightMultiplier. The
// engine eases the torch's direction toward the clean camera's and keeps it in
// the player; that stays the engine's. At the trap the torch update has just
// loaded the direction into two registers to lay the beam out from, and only
// those registers are turned, so nothing the game keeps sees a turned torch.
//
// The turn is the one the head pose gave the drawn view (the last commit's
// clean and drawn rows) about its own axis, times the multiplier: the
// clean-to-drawn turn is the head's turn as the view got it, about the body's
// up on foot and the camera's own up elsewhere.
namespace uht::nms::torch {

// The trap for the torch update; the backend arms it with the camera commits.
breakpoint::Trap Install(const Torch& torch, std::uintptr_t moduleBase);

// How near the body's up or down the turn may take the beam. The update lays
// the beam out from the direction's part across the body's up, which reverses
// once a turn carries the direction over the pole, and the beam would swing
// round behind the player.
inline constexpr double kMaxElevationDeg = 80.0;

namespace detail {

// Halvings of the multiplier when the full turn goes too far: 2^-16 of it.
inline constexpr int kBisections = 16;

inline double Elevation(const float* d, const float* up) {
    const double dn = std::sqrt(double(d[0]) * d[0] + double(d[1]) * d[1] + double(d[2]) * d[2]);
    const double un = std::sqrt(double(up[0]) * up[0] + double(up[1]) * up[1] + double(up[2]) * up[2]);
    return std::fabs(double(d[0]) * up[0] + double(d[1]) * up[1] + double(d[2]) * up[2]) / (dn * un);
}

inline void Carry(const float* in, float* out, const float* clean, const float* drawn, double multiplier) {
    float carried[3][4] = {{in[0], in[1], in[2], 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    ::cameraunlock::effects::CarryTurn(carried, reinterpret_cast<const float(*)[4]>(clean), reinterpret_cast<const float(*)[4]>(drawn), multiplier);
    for (int i = 0; i < 3; ++i) out[i] = carried[0][i];
}

}  // namespace detail

// `direction` (xyz; w kept) turned from the clean rows' frame toward the drawn
// rows' by `multiplier` times that turn. Rows are right, up and back, four
// floats each, in the engine's world frame, as is `up`. Where the full turn
// would take the direction nearer the body's up or down than
// kMaxElevationDeg allows (or than it already was), the multiplier is cut to
// the most that does not.
inline void Turn(float* direction, const float* up, const float* clean, const float* drawn, double multiplier) {
    const double limit = std::fmax(detail::Elevation(direction, up), std::sin(kMaxElevationDeg / kRadToDeg));
    float out[3];
    detail::Carry(direction, out, clean, drawn, multiplier);
    if (detail::Elevation(out, up) > limit) {
        double lo = 0, hi = multiplier;
        for (int i = 0; i < detail::kBisections; ++i) {
            const double mid = 0.5 * (lo + hi);
            detail::Carry(direction, out, clean, drawn, mid);
            (detail::Elevation(out, up) > limit ? hi : lo) = mid;
        }
        detail::Carry(direction, out, clean, drawn, lo);
    }
    for (int i = 0; i < 3; ++i) direction[i] = out[i];
}

}  // namespace uht::nms::torch
