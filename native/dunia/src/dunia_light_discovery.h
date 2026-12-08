// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Finds the player's flashlight in a Dunia module: the component that owns the
// light, its spawn and its destructor, where it keeps the light entity, and
// the entity matrix setter every entity's transform goes through. Read in Far
// Cry 5 (FC_m64.dll, far-cry-5-headtracking's notes, "Headlight follows the
// head") and Far Cry 6 (FC_m64d3d12.dll, far-cry-6-headtracking
// src/headlight.cpp); nothing is pinned per build.
namespace uht::dunia::light {

struct Headlight {
    std::uint32_t params = 0;      // HeadLightParam's offset in the game's parameter block
    std::uintptr_t spawn = 0;      // the component's spawn slot target
    std::uintptr_t destroy = 0;    // its deleting destructor's slot target
    std::uintptr_t vtable = 0;
    std::uint32_t handle = 0;      // component + handle -> the light handle
    std::uint32_t entity = 0;      // handle + entity -> the light entity
    std::uintptr_t setMatrix = 0;  // SetWorldMatrix(entity, const float rows[4][4], extra)
};

struct Result {
    std::optional<Headlight> found;
    std::string why;  // the step that found none, or more than one
};

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

std::vector<std::string> Describe(const Headlight& h, std::uintptr_t base);

}  // namespace uht::dunia::light
