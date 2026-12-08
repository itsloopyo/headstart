// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include "dark_math.h"
#include "discover.h"

// What is air and what is solid, asked through the engine's own cell lookup:
// the level is the air its cells hold, and a point in no cell is inside the
// level's solid. Objects (doors, crates, characters) are not cells, so they
// are neither seen nor in the way.
namespace uht::dark::world {

// The cell `p` is in, or -1 inside solid. `hint` is the cell to try first,
// and is set to the one found. The game thread, with a level loaded.
int CellAt(const found::CellLookup& lookup, const V3& p, int& hint);

// How far along `dir` (a unit vector) from `from` the first solid is, to
// within `precision`, looking `reach` far in steps of `step`; `reach` itself
// when it meets none; nothing when `from` is in solid. `cellAt(point, hint)`
// is the lookup.
template <class CellFn>
std::optional<double> FirstSolid(CellFn&& cellAt, const V3& from, const V3& dir, double reach, double step, double precision) {
    int hint = -1;
    if (cellAt(from, hint) < 0) return std::nullopt;
    double free = 0;
    const int steps = static_cast<int>(std::ceil(reach / step));
    for (int i = 1; i <= steps; ++i) {
        const double t = std::fmin(reach, step * i);
        if (cellAt(from + dir * t, hint) >= 0) {
            free = t;
            continue;
        }
        double solid = t;
        while (solid - free > precision) {
            const double mid = 0.5 * (free + solid);
            (cellAt(from + dir * mid, hint) >= 0 ? free : solid) = mid;
        }
        return free;
    }
    return reach;
}

inline std::optional<double> FirstSolid(const found::CellLookup& lookup, const V3& from, const V3& dir, double reach, double step,
                                        double precision) {
    return FirstSolid([&](const V3& p, int& hint) { return CellAt(lookup, p, hint); }, from, dir, reach, step, precision);
}

}  // namespace uht::dark::world
