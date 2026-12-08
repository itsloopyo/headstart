// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <cameraunlock/memory/safe_memory.h>

#include "../../avalanche2/src/avalanche2_math.h"
#include "discover.h"

// The running game, read through what discovery found. Reads are guarded: an
// object the game is letting go of may already be freed, and that must not
// take the game down.
namespace uht::avalanche1::game {

// The image's load address, for the RVAs discovery found.
void Init(std::uintptr_t imageBase);
std::uintptr_t At(std::uint32_t rva);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

// The player's character, or 0 while there is none.
std::uintptr_t Character(const found::Player& player);

// Where the character's head bone is in the world: its model-space position
// carried by the character's world matrix, as the game's own head position
// reads it. Nothing when the model or the matrix does not read or the
// position is not finite.
std::optional<::uht::vec::V3> HeadWorld(const found::Head& head, std::uintptr_t character);

}  // namespace uht::avalanche1::game
