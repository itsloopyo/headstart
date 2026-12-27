// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include <cameraunlock/memory/process_memory.h>

namespace uht::eyes {

// Copies the object at `from`, whose size is not known, into `bytes`, and what lies before it into `before`. Answers how
// much of `bytes` was read, in halves of it, or 0 for less than `least`. What lies before is read a word at a time from
// the object back, and is nothing from where it does not read: an object that begins a block of memory may have none
// before it.
inline std::size_t CopyAround(const ::cameraunlock::memory::Memory& mem, std::uintptr_t from, std::span<std::uint8_t> before,
                              std::span<std::uint8_t> bytes, std::size_t least) {
    std::size_t copied = bytes.size();
    while (copied >= least && !mem.Read(from, bytes.data(), copied)) copied /= 2;
    if (copied < least) return 0;
    std::ranges::fill(before, std::uint8_t{0});
    constexpr std::size_t kWord = 8;
    for (std::size_t back = kWord; back <= before.size(); back += kWord)
        if (!mem.Read(from - back, before.data() + before.size() - back, kWord)) break;
    return copied;
}

}  // namespace uht::eyes
