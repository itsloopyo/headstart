// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <cstring>
#include <optional>

// What a 4A virtual cast does to its object. The engine's casts on the player
// and its components are `mov rax, rcx ; ret` for the class itself, and an
// adjustor thunk `sub rcx, n ; jmp` to that for a base further in
// (metro-exodus-enhanced-edition-headtracking's notes: "Every virtual
// call in it is mov rax, rcx; ret reached through an adjustor thunk").
namespace uht::four_a::cast {

// The shift the function at `fn` makes to its object, or nothing for a
// function of any other shape. `read(address, buffer, length)` reads code.
template <class Read>
std::optional<std::int64_t> Shift(Read read, std::uint64_t fn) {
    std::uint8_t c[12] = {};
    if (!read(fn, c, 4)) return std::nullopt;
    if (c[0] == 0x48 && c[1] == 0x8B && c[2] == 0xC1 && c[3] == 0xC3) return 0;
    std::int64_t by = 0;
    std::uint64_t jmp = 0;
    if (c[0] == 0x48 && c[1] == 0x81 && c[2] == 0xE9) {
        if (!read(fn, c, 12) || c[7] != 0xE9) return std::nullopt;
        std::int32_t imm = 0;
        std::memcpy(&imm, c + 3, 4);
        by = imm;
        jmp = fn + 7;
    } else if (c[0] == 0x48 && c[1] == 0x83 && c[2] == 0xE9) {
        if (!read(fn, c, 9) || c[4] != 0xE9) return std::nullopt;
        by = static_cast<std::int8_t>(c[3]);
        jmp = fn + 4;
    } else {
        return std::nullopt;
    }
    std::int32_t rel = 0;
    std::memcpy(&rel, c + (jmp - fn) + 1, 4);
    const std::uint64_t to = jmp + 5 + static_cast<std::int64_t>(rel);
    if (!read(to, c, 4) || !(c[0] == 0x48 && c[1] == 0x8B && c[2] == 0xC1 && c[3] == 0xC3)) return std::nullopt;
    return -by;
}

}  // namespace uht::four_a::cast
