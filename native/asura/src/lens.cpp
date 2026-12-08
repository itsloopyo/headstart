// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lens.h"

#include <cmath>

namespace uht::asura::lens {
namespace {

bool Near(double a, double b) { return std::isfinite(a) && std::fabs(a - b) <= 1e-4 * std::fmax(1.0, std::fabs(b)); }

// Half an angle, then 1 / its cosine, its tangent and 1 / the tangent.
bool Block(const float* f, double& tan) {
    const double half = f[0];
    if (!(half > 0.01 && half < 1.56)) return false;
    tan = std::tan(half);
    return Near(f[1], 1.0 / std::cos(half)) && Near(f[2], tan) && Near(f[3], 1.0 / tan);
}

}  // namespace

std::optional<Found> Find(const float* floats, std::size_t count) {
    std::optional<Found> found;
    for (std::size_t i = 0; i + 10 <= count; ++i) {
        const float* a = floats + i;
        double tanH = 0, tanV = 0;
        if (!(a[0] > 0.1f) || !Near(a[1], 1.0 / a[0])) continue;
        if (!Block(a + 2, tanH) || !Block(a + 6, tanV)) continue;
        if (!Near(tanH, a[0] * tanV)) continue;
        if (found) return std::nullopt;
        found = Found{static_cast<std::uint32_t>((i + 6) * 4)};
    }
    return found;
}

}  // namespace uht::asura::lens
