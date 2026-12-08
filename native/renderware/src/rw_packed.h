// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "rw_math.h"
#include "rw_types.h"

// Bully's RenderWare packs a frame's matrix into 0x34 bytes: a 3x3 whose
// columns are the frame's right, up and at, then the position (and a word
// the game keeps). Where its RwFrame holds the modelling matrix and the world
// (LTM) is read off the game's code (the profile's [layout]).
namespace uht::rw::packed {

inline constexpr std::size_t kParent = 0x04;

struct Matrix {
    float m[12];
};

inline Matrix* Modelling(std::uintptr_t f) { return reinterpret_cast<Matrix*>(f + CurrentLayout().frameModelling); }
inline Matrix* Ltm(std::uintptr_t f) { return reinterpret_cast<Matrix*>(f + CurrentLayout().frameLtm); }
// From the frame's start to the end of the later matrix.
inline std::size_t Extent() { return std::max(CurrentLayout().frameModelling, CurrentLayout().frameLtm) + sizeof(Matrix); }

inline Affine FromPacked(const Matrix& p) {
    return {{p.m[0], p.m[3], p.m[6]}, {p.m[1], p.m[4], p.m[7]}, {p.m[2], p.m[5], p.m[8]}, {p.m[9], p.m[10], p.m[11]}};
}

inline void ToPacked(const Affine& a, Matrix& p) {
    const V3 cols[3] = {a.x, a.y, a.z};
    for (int c = 0; c < 3; ++c) {
        p.m[c] = static_cast<float>(cols[c].x);
        p.m[3 + c] = static_cast<float>(cols[c].y);
        p.m[6 + c] = static_cast<float>(cols[c].z);
    }
    Store(a.t, p.m + 9);
}

}  // namespace uht::rw::packed
