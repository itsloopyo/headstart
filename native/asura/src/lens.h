// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

// Where a view keeps its field of view. Asura's FOV setter writes, at some
// offset A in the view: the aspect at A and its inverse at A + 4, then a block
// of four floats for each axis, the horizontal at A + 8 and the vertical at
// A + 0x18: half the angle in radians, 1 / cos of it, its tangent, and 1 / the
// tangent (Aliens vs. Predator puts A at 0xE4, Sniper Elite V2 Remastered at
// 0x100; both games' FOV setters read in their running code). The offset is
// found in a live view by those relations, so nothing names it per game.
namespace uht::asura::lens {

struct Found {
    std::uint32_t vertical = 0;  // byte offset of the vertical half angle
};

// The one offset in `floats` (a view read as floats) whose two blocks hold,
// aspect first. Nothing when none or more than one does.
std::optional<Found> Find(const float* floats, std::size_t count);

// tan(vertical FOV / 2) of a view whose block is at `f`.
inline double TanHalfVertical(const float* floats, const Found& f) { return floats[f.vertical / 4 + 2]; }

}  // namespace uht::asura::lens
