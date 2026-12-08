// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <optional>

// The turn [weapon] gives the weapon camera. Through a FOV narrower than the
// world's, an angle off the view looks wider on screen by the ratio of the two
// half-angle tangents. So for the clean aim to land, drawn through the
// weapon's FOV, where the world draws it, its sideways and upward parts in the
// drawn view are scaled by that ratio and its forward part kept; the weapon is
// turned by the shortest arc from the clean aim onto that. Shortest arc adds no
// spin about the aim, so the weapon keeps the roll it had.
namespace uht::exported::weapon {

using V3 = std::array<double, 3>;

inline double Dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

inline V3 Cross(const V3& a, const V3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

// Below this the clean aim is edge-on to the drawn view, or behind it, and
// the scaling stops meaning anything.
constexpr double kMinAimForward = 0.05;

struct Turn {
    V3 from, to;  // unit

    V3 Apply(const V3& v) const {
        const V3 k = Cross(from, to);
        const V3 kv = Cross(k, v);
        const V3 kkv = Cross(k, kv);
        const double c = 1 + Dot(from, to);
        return {v[0] + kv[0] + kkv[0] / c, v[1] + kv[1] + kkv[1] / c, v[2] + kv[2] + kkv[2] / c};
    }
};

inline std::optional<V3> Unit(const V3& v) {
    const double n = std::sqrt(Dot(v, v));
    if (!(n > 1e-9)) return std::nullopt;
    return V3{v[0] / n, v[1] / n, v[2] / n};
}

// `aim` the clean look direction, `right`, `up` and `look` the drawn view's
// basis, all unit; `ratio` the tangent of the weapon's half FOV over the
// world's. Nothing when the aim is not ahead of the drawn view or the ratio is
// not in (0, 1].
inline std::optional<Turn> AimTurn(const V3& aim, const V3& right, const V3& up, const V3& look, double ratio) {
    const double x = Dot(aim, right), y = Dot(aim, up), z = Dot(aim, look);
    if (!(z > kMinAimForward) || !(ratio > 0) || !(ratio <= 1)) return std::nullopt;
    const auto to = Unit({right[0] * x * ratio + up[0] * y * ratio + look[0] * z, right[1] * x * ratio + up[1] * y * ratio + look[1] * z,
                          right[2] * x * ratio + up[2] * y * ratio + look[2] * z});
    const auto from = Unit(aim);
    if (!to || !from) return std::nullopt;
    return Turn{*from, *to};
}

}  // namespace uht::exported::weapon
