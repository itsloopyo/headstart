// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

// What the view takes from the game's globals, with no game in it, so the
// tests can hold it to the rules.
namespace uht::ctg::held {

// What the game's UI script functions read (discover.h Gates).
struct State {
    std::int32_t pauseCount = 0;
    std::uint8_t photoMode = 0;
    // The cinematic player global's value, and the byte its +8 points at when
    // it is set; that byte is behind a pointer and may not read.
    std::uintptr_t cinematicPlayer = 0;
    std::optional<std::uint8_t> cinematicPlaying;
};

// Why the pose is held off, or "" when it applies. `cutscenesTracked` is the
// player's CutsceneTracking: a cinematic is the one hold it lifts.
inline std::string For(const State& s, bool cutscenesTracked) {
    if (s.pauseCount > 0) return "the game is paused (gml_is_game_paused's count is " + std::to_string(s.pauseCount) + ")";
    if (s.photoMode) return "photo mode is up";
    if (cutscenesTracked || !s.cinematicPlayer) return {};
    if (!s.cinematicPlaying) return "the cinematic player's state does not read";
    if (*s.cinematicPlaying) return "a cinematic plays";
    return {};
}

// The FOV the copy draws at: the override while it is above 0, else the
// camera's own clamped to `widest` (the copy's minss).
inline float DrawnFov(float override, float own, float widest) { return override > 0 ? override : (std::fmin)(own, widest); }

// Whether the copy hands the game's rows on this frame: x, y and z of each
// finite. When it does not, what the render camera holds is the last pose.
inline bool RowsCopied(const float rows[3][4]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (!std::isfinite(rows[i][j])) return false;
    return true;
}

}  // namespace uht::ctg::held
