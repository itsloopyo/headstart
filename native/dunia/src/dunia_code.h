// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include <cameraunlock/memory/memory_view.h>

// What every discovery reads the game's code with, whatever its width.
namespace uht::dunia::code {

// Where a jmp rel32 chain from `at` ends (an import thunk, an
// incremental-link thunk, a hook trampoline), followed at most four jumps.
inline std::uintptr_t Follow(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    for (int hops = 0; hops < 4; ++hops) {
        std::array<std::uint8_t, 5> b{};
        if (!mem.Read(at, b.data(), b.size()) || b[0] != 0xE9) return at;
        std::int32_t rel = 0;
        std::memcpy(&rel, b.data() + 1, 4);
        at = at + 5 + rel;
    }
    return at;
}

}  // namespace uht::dunia::code
