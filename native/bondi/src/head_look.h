// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// What head_turn.cpp does with the player's look-at node on each of its
// updates, apart from the game: the node's state, whether its target is a
// point, whether the look on it is the one head_turn.cpp holds, and how far
// the head has turned the drawn view.
namespace uht::bondi::head {

// The values of TB::HeadLookAtNode's state byte, read off its update's
// switch at load (layout.cpp FindHead).
struct NodeStates {
    std::uint8_t off, fadingIn, fadingOut, on, held;
};

// A held look starts past kStartDeg of head turn, so a head at rest leaves the
// game alone, lets go under kReleaseDeg, and is at full strength by kFullDeg,
// so a turn past that is followed whole.
constexpr double kStartDeg = 3.0, kReleaseDeg = 1.5, kFullDeg = 5.0;

enum class Act {
    Pass,       // the update runs as the game left the node
    TurnGames,  // the game's own target, carried round the eye, for this update
    Hold,       // a look held ahead of the drawn view
    Release,    // the held look given back, to fade out the game's way
};

// `ours` is the look head_turn.cpp holds; `turned` is a frame drawn with the
// head on, and `deg` how far it turned the view.
inline Act Decide(const NodeStates& s, std::uint8_t state, bool targetIsPoint, bool ours, bool turned, double deg) {
    if (!ours && targetIsPoint && (state == s.fadingIn || state == s.on || state == s.held)) return turned ? Act::TurnGames : Act::Pass;
    if (turned && deg > (ours ? kReleaseDeg : kStartDeg)) return Act::Hold;
    return ours ? Act::Release : Act::Pass;
}

// The strength of a held look `deg` off the game's view.
inline double HeldStrength(double deg) {
    const double s = (deg - kReleaseDeg) / (kFullDeg - kReleaseDeg);
    return s < 0 ? 0 : s > 1 ? 1 : s;
}

}  // namespace uht::bondi::head
