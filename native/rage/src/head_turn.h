// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "drawn_frame.h"

// When the player's head is turned along the drawn view, and toward what.
namespace uht::rage {

// The look starts at 3 degrees of turn and ends under 2, so tracker noise
// around one threshold does not start and clear it every frame.
inline constexpr double kHeadLookFromDeg = 3.0;
inline constexpr double kHeadLookUntilDeg = 2.0;

// The turn below which the head is left to the game.
inline constexpr double HeadLookThresholdDeg(bool looking) { return looking ? kHeadLookUntilDeg : kHeadLookFromDeg; }

// How far along the drawn view the look point sits. The view starts at the
// camera, some metres behind the head in third person; this far out that
// offset turns the head less than 2 degrees off the view (at 10 m a 60 degree
// turn asked the head for about 77).
inline constexpr float kHeadLookReachM = 100.0f;

// The point the head looks at: kHeadLookReachM along the drawn view from its eye.
inline void HeadLookPoint(const Frame& f, float out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = f.drawn[12 + i] - f.drawn[8 + i] * kHeadLookReachM;
}

}  // namespace uht::rage
