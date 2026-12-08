// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image_functions.h"

// The function the game hands each frame's camera to. A render viewport keeps this
// frame's camera matrix and the last frame's, and builds its view matrices and
// motion data from both, so the camera is set through one function that stores
// the previous matrix's four rows through rcx (r8 the matrix) and then jumps to
// the one that stores the current matrix's four rows (rdx the matrix). Read in
// RDR2: RVA 0x26f6dfc and 0x26f6ff4, rows at +0x1c0 and +0xc0. Turning only the
// current matrix leaves the motion data on the clean camera and every frame
// smears like a fast turn, so the hook takes the pair.
namespace uht::rage {

struct CameraSetter {
    std::uintptr_t withPrevious = 0;  // (viewport, current, previous)
    std::uintptr_t current = 0;       // (viewport, current)
    std::uint32_t camera = 0;         // where the viewport keeps the current matrix's rows
    std::uint32_t previousCamera = 0;
};

// The one function that stores four rows through rcx and ends in a jump to
// another that does, with the offsets each keeps its matrix argument's rows at:
// the rows loaded from [r8] and [rdx], 16 bytes apart, each stored at the same
// offset plus its row (the w lane may be cleared on the way). Only stores with
// a 32-bit displacement are seen, and a setter with an SSSE3, SSE4 or VEX
// instruction in it does not decode, so either refuses. Nothing, with
// `why` set, when there is not exactly one.
std::optional<CameraSetter> FindCameraSetter(std::uintptr_t imageBase, std::size_t imageSize,
                                             const std::vector<FunctionRange>& functions, std::string& why);

// Where the viewport keeps its 4x4 projection. The setter calls one function
// that rebuilds the viewport's combined matrices, and it loads the projection's
// four rows through rcx before it calls or branches; the projection is built
// by a caller of that function with a perspective's shape, seen in stores with
// 32-bit displacements: scale across at +0, scale up at +0x14, the depth terms
// at +0x28 and +0x38 and -1 at +0x2c. Read in RDR2: the rebuild at RVA
// 0x26f5e40 loads +0x80, and 0x26f63fc builds +0x80 and +0x180, the second one
// the rebuild never reads. Nothing, with `why` set, unless exactly one offset
// is both.
std::optional<std::uint32_t> FindProjection(std::uintptr_t imageBase, std::size_t imageSize,
                                            const std::vector<FunctionRange>& functions, const CameraSetter& setter,
                                            std::string& why);

}  // namespace uht::rage
