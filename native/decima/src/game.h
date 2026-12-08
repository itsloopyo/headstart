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
namespace uht::decima::game {

// The image's load address, for the RVAs discovery found.
void Init(std::uintptr_t imageBase);
std::uintptr_t At(std::uint32_t rva);

// Sets (`on`) or clears the bits of `mask` in the byte at `at` in one locked
// step, leaving the byte's other bits as they are at that moment. The byte as
// it was before, nothing when it faults.
std::optional<std::uint8_t> SetBits(std::uintptr_t at, std::uint8_t mask, bool on);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

}  // namespace uht::decima::game
