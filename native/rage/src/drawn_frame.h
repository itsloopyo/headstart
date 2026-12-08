// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <cstring>

#include "camera_matrix.h"

namespace uht::rage {

// The game viewport's last frame: the camera it was handed and the one it drew
// (rows right, up, back, position in metres), the tangents of half its field
// of view across and up, from its projection, and when it was drawn.
struct Frame {
    float clean[kMatrixFloats];
    float drawn[kMatrixFloats];
    double tanX, tanY;
    std::uint64_t tick;  // GetTickCount64 when it was drawn
};

// A frame older than this is a view no longer drawn (a pause, a menu, a load).
inline constexpr std::uint64_t kFrameStaleMs = 200;

// A frame stamped after `nowMs` was taken (the render thread stores it between
// the reader's clock and its read) is fresh, not 2^64 ms old.
inline bool Fresh(const Frame& f, std::uint64_t nowMs) { return f.tick >= nowMs || nowMs - f.tick <= kFrameStaleMs; }

// Whether the head pose moved the drawn camera off the clean one.
inline bool Posed(const Frame& f) { return std::memcmp(f.clean, f.drawn, sizeof(f.clean)) != 0; }

}  // namespace uht::rage
