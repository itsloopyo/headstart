// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <cameraunlock/memory/safe_memory.h>

// The running game, read through what discovery found. Reads are guarded: an
// object the game is letting go of may already be freed memory, and that must
// not take the game down.
namespace uht::asobo::game {

// The image's load address, for the RVAs discovery found.
void Init(std::uintptr_t imageBase);
std::uintptr_t At(std::uint32_t rva);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

}  // namespace uht::asobo::game
