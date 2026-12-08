// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include "cathode_math.h"

// Where an overlay's Scaleform viewport is put, with no game in it (hud.cpp).
namespace uht::cathode::hud {

// GFx::Viewport's first six ints.
struct Viewport {
    int bufferWidth, bufferHeight, left, top, width, height;
};

// Whether `v` reads as a viewport a frame is drawn in: what the code reading
// found is checked with this before anything is written.
inline bool Plausible(const Viewport& v) {
    return v.bufferWidth >= 320 && v.bufferWidth <= 16384 && v.bufferHeight >= 200 && v.bufferHeight <= 16384 && v.width > 0 &&
           v.height > 0 && v.width <= 2 * v.bufferWidth && v.height <= 2 * v.bufferHeight;
}

struct Origin {
    int left = 0, top = 0;
};

// One overlay's viewport origin as the game drew it, and what was last
// written over it.
struct Baseline {
    std::uintptr_t player = 0;
    int left = 0, top = 0;
    // What was last written, so a value the game has rewritten since (a
    // resolution change, a new level's movie) is taken as the new baseline.
    int writtenLeft = 0, writtenTop = 0;
    bool moved = false;
    // Whether what was last written is off the baseline, still to be put back.
    bool shifted = false;

    // The origin to write over `v`, drawn by `player`: the baseline moved so
    // the viewport's centre lands on `aim` (NDC), or the baseline itself
    // without one. Records it as written.
    Origin Next(std::uintptr_t drawnBy, const Viewport& v, std::optional<Ndc> aim) {
        if (player != drawnBy || !moved || v.left != writtenLeft || v.top != writtenTop) {
            player = drawnBy;
            left = v.left;
            top = v.top;
        }
        Origin o{left, top};
        if (aim) {
            // NDC y points up, the viewport's down.
            o.left += static_cast<int>(std::lround(aim->x * v.width * 0.5));
            o.top -= static_cast<int>(std::lround(aim->y * v.height * 0.5));
        }
        writtenLeft = o.left;
        writtenTop = o.top;
        moved = true;
        shifted = o.left != left || o.top != top;
        return o;
    }
};

}  // namespace uht::cathode::hud
