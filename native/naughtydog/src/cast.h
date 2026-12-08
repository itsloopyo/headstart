// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "discover.h"
#include "nd_math.h"

// The engine's own collision cast (discover.h Cast), run start to finish on one
// probe and waited for, with the filter the third-person camera's aim probe is
// cast with. It waits as the game's own synchronous casts do, so it runs only
// inside one of the game's jobs.
namespace uht::nd::cast {

struct Hit {
    double fraction = 1.0;  // of the way from start to end, where the probe met something
    V3 contact;             // where it touched it
};

struct Answer {
    bool ran = false;  // false: the job did not finish
    std::vector<Hit> hits;
};

// The camera's aim probe as the game builds it each time it casts: its filter, how far ahead of the eye it starts,
// how long it is and its radius, in metres.
struct Settings {
    std::vector<std::uint8_t> filter;
    double start = 0, length = 0, radius = 0;
};

class Caster {
public:
    // Throws when the job will not fit the room kept for it.
    Caster(std::uintptr_t module, const found::Cast& c);

    // The aim probe's settings for `player` (or none), built as the camera builds them: the filter then carries the
    // player, as the camera's own does, and some of the player's weapons widen the probe. With a player it reads the
    // player, so it is called where the game's own camera is, on the game's side of the frame. Throws when the settings
    // will not fit the room kept for them or are not numbers a probe could have.
    Settings Settle(void* player) const;

    // A sphere of `radius` metres, or a ray at 0, from `from` to `to`, in the world's metres, with the filter of
    // `with`, keeping up to `most` of what it meets, in the order the engine gives them, in `out`, whose list of hits
    // keeps its room from one cast to the next. Throws when the engine answers a fraction that is not one.
    void Cast(const Settings& with, const V3& from, const V3& to, double radius, int most, Answer& out) const;

private:
    std::uintptr_t module_;
    found::Cast c_;
};

}  // namespace uht::nd::cast
