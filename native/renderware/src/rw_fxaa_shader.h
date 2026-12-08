// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

// The FXAA pass's shaders for Direct3D 9 (vs_3_0 and ps_3_0: ps_3_0 has to be
// paired with a vertex shader, and the edge search needs more than ps_2_0
// allows). The pixel shader follows the steps of Timothy Lottes' FXAA 3.11
// "quality" variant as he described them (NVIDIA, 2011): a local contrast
// test, the edge's direction from the 3x3 neighbourhood, a search along the
// edge for its two ends, a blend toward the far side by how near the pixel is
// to the nearer end, and a sub-pixel blend for single-pixel detail. The
// tuning numbers are FXAA 3.11's defaults and the step sizes of its quality
// preset 39; the shader code itself is written here, not copied from NVIDIA's.
namespace uht::rw::fxaa_shader {

struct Compiled {
    std::vector<std::uint32_t> vertex, pixel;
};

// Compiles both with d3dcompiler_47.dll, which must be loaded or loadable.
// Throws with the compiler's own message when either does not compile.
Compiled Compile();

}  // namespace uht::rw::fxaa_shader
