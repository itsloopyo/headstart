// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// Reading the fields of x64 instructions out of the image, which hold them
// unaligned.
namespace uht::bedrock::discovery {

constexpr unsigned char kCallRel32 = 0xE8;
constexpr std::uint32_t kCallRel32Length = 5;

inline std::uint32_t Read32(const unsigned char* p) {
    std::uint32_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

inline std::int32_t ReadInt32(const unsigned char* p) {
    std::int32_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

// Hands `visit`, in order, every offset at or after `begin` in `code` that
// holds `byte` and has `width` bytes from it before `end`. memchr reads many
// bytes a step, so a scan of the whole of .text keyed on one byte costs a
// fraction of a loop that tests every position.
template <typename Visit>
void ForEachByte(const unsigned char* code, std::size_t begin, std::size_t end, std::size_t width, unsigned char byte,
                 Visit&& visit) {
    if (end < width) return;
    const unsigned char* const stop = code + (end - width + 1);
    for (const unsigned char* p = code + begin; p < stop; ++p) {
        p = static_cast<const unsigned char*>(std::memchr(p, byte, static_cast<std::size_t>(stop - p)));
        if (p == nullptr) return;
        visit(static_cast<std::size_t>(p - code));
    }
}

// Where the call rel32 at RVA `call` (its E8 at `code`) goes.
inline std::uint32_t CallRel32Target(const unsigned char* code, std::uint32_t call) {
    return static_cast<std::uint32_t>(call + kCallRel32Length + ReadInt32(code + 1));
}

}  // namespace uht::bedrock::discovery
