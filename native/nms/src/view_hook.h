// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include "breakpoint.h"
#include "discovery.h"
#include "frame.h"
#include "pose_applier.h"
#include "profile.h"

namespace uht::nms::view {

// Traps each camera commit discovery found. At each, the camera the engine has
// just written is the clean one; the head pose goes on the rows the renderer
// projects from (camera + renderRows) and, through cull.h, the play state's
// copy of the camera the renderer culls with, and nowhere else, so the camera's own
// rows, which aim, interaction, movement, the multi-tool and every other
// gameplay reader take through the camera manager, keep the engine's own
// value (no-mans-sky-headtracking build_profile.h decoupleByRowBlock: "the
// torch stays with the mouse while the view follows the head", confirmed by
// the player).
// Returns the commit traps, which the backend arms with any others.
std::vector<breakpoint::Trap> Install(const Resolved& resolved, std::uintptr_t moduleBase, uht::view::Session& session, const profile::Profile& prof);

// The last frame's clean rows and the rows drawn from them, with the vertical
// FOV they were drawn at; nothing while no pose is on the view, or once the
// commits have stopped (a menu over the world, a camera the backend does not
// trap). Any thread.
struct Pair {
    float clean[kRowFloats];
    float drawn[kRowFloats];
    double vfovDeg;
};
std::optional<Pair> LastPair();

// Of the last few pairs, the newest whose drawn rows are `rows` (kRowFloats,
// bit for bit); nothing when none is. Any thread.
std::optional<Pair> PairDrawnAs(const float* rows);

// The last `N` pairs published, for a reader that holds a frame's drawn rows
// and needs that frame's clean ones rather than the newest commit's.
template <std::size_t N>
struct RecentPairs {
    Pair items[N]{};
    std::size_t next = 0, count = 0;

    void Add(const Pair& p) {
        items[next] = p;
        next = (next + 1) % N;
        if (count < N) ++count;
    }
    const Pair* DrawnAs(const float* rows) const {
        for (std::size_t i = 0; i < count; ++i) {
            const Pair& p = items[(next + N - 1 - i) % N];
            if (std::memcmp(p.drawn, rows, sizeof(p.drawn)) == 0) return &p;
        }
        return nullptr;
    }
};

}  // namespace uht::nms::view
