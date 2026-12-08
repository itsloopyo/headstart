// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "mtf_math.h"

// The arithmetic of [head] (head_turn.h), apart from the game so the tests
// can hold it.
namespace uht::mtf::head_turn {

// A turn in the shared frame applied to a vector of the game's.
inline V3 Turned(const cu::FQuat4d& q, const V3& v) { return FromSharedDir(cu::QuatRotateVec(q, ToSharedDir(v))); }

// A joint's world matrix (rows: its axes, then its place) turned by `q` about `about`.
inline void TurnMatrix(std::array<float, 16>& m, const cu::FQuat4d& q, const V3& about) {
    for (int row = 0; row < 3; ++row) {
        const V3 r = Turned(q, V3{m[row * 4], m[row * 4 + 1], m[row * 4 + 2]});
        m[row * 4] = static_cast<float>(r.x), m[row * 4 + 1] = static_cast<float>(r.y), m[row * 4 + 2] = static_cast<float>(r.z);
    }
    const V3 t = about + Turned(q, V3{m[12] - about.x, m[13] - about.y, m[14] - about.z});
    m[12] = static_cast<float>(t.x), m[13] = static_cast<float>(t.y), m[14] = static_cast<float>(t.z);
}

// The model's facing as a yaw in the shared frame (degrees), from its
// uCoord.mQuat `q` (x, y, z, w) turning the model's forward, +z; nothing when
// that has no level heading.
inline std::optional<double> FacingYaw(const std::array<float, 4>& q) {
    // v + 2w(q x v) + 2 q x (q x v), for v = (0, 0, 1)
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    const V3 f{2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)};
    const cu::FVector s = ToSharedDir(f);
    if (!std::isfinite(s.X) || !std::isfinite(s.Y) || (s.X == 0 && s.Y == 0)) return std::nullopt;
    return std::atan2(s.Y, s.X) * kDegPerRad;
}

// Which joints are `top` or under it: a parent always comes before its children.
inline std::vector<char> Under(const std::vector<int>& parent, std::uint32_t top) {
    std::vector<char> under(parent.size(), 0);
    for (std::size_t i = 0; i < parent.size(); ++i) {
        const int p = parent[i];
        under[i] = i == top || (p >= 0 && static_cast<std::size_t>(p) < i && under[p]);
    }
    return under;
}

}  // namespace uht::mtf::head_turn
