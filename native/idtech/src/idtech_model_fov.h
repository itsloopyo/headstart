// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "typeinfo.h"

// renderView_t's own FOVs for first-person models: the hands and the gun, and
// a second for objects such as the equipment launcher (the type table's own
// note on customViewProjectionMatrix2). DOOM Eternal's render function builds
// customViewProjectionMatrix from weaponFOVX and weaponFOVY, and
// customViewProjectionMatrix2 from customFOV2X and customFOV2Y, beside the
// world's from fov_x and fov_y (DOOMEternalx64vk.exe 1.0.56.0 0x1d6ddb0 and
// 0x1d6de3e), and does not read inhibitModelFovScale there. In play the world
// was drawn at 89.98 by 58.72 degrees, the first at 73.78 by 45.79 and the
// second at 71.98 by 44.46, so a 20 degree head turn moved the shotgun's
// muzzle 245 pixels where it moved the crosshair 172 (rig run 2026-12-15).
namespace uht::idtech::model_fov {

struct Pair {
    float x = 0, y = 0;
};
inline constexpr std::size_t kMaxPairs = 2;
using Saved = std::array<Pair, kMaxPairs>;

struct Layout {
    std::int32_t world = 0;  // fov_x, with fov_y after it
    std::array<std::int32_t, kMaxPairs> pairs{};  // each an x with its y after it
    std::size_t count = 0;

    std::string Describe() const;
};

// No pairs where the type tables name none; DOOM and Wolfenstein II scale the
// model's own FOV instead (inhibitModelFovScale).
Layout Find(const idt::TypeInfo& types);

// Gives every pair of `view` the world's FOV, and hands back what they held.
Saved DrawAtWorlds(std::uintptr_t view, const Layout& l);
void PutBack(std::uintptr_t view, const Layout& l, const Saved& saved);

}  // namespace uht::idtech::model_fov
