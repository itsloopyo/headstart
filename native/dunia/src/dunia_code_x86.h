// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "dunia_code.h"
#include "hde/hde32.h"

// The 32-bit builds' code and data as the discoveries read them (Far Cry 2's
// Dunia.dll, Far Cry 3 Blood Dragon's FC3.dll), decoded with hde32. The tests
// and dunia_scan read these builds from a 64-bit process, so every pointer
// the image holds is read as 32 bits.
namespace uht::dunia::code {

inline bool DecodeAt(const cameraunlock::memory::Memory& mem, std::uintptr_t at, hde32s& hs) {
    std::array<std::uint8_t, 16> b{};
    if (!mem.Read(at, b.data(), b.size())) return false;
    return hde32_disasm(b.data(), &hs) != 0 && !(hs.flags & F_ERROR);
}

inline std::uintptr_t Ptr32(const cameraunlock::memory::Memory& mem, std::uintptr_t at) { return mem.Or0<std::uint32_t>(at); }

// Where the call rel32 `hs` at `at` goes.
inline std::uintptr_t CallTarget(std::uintptr_t at, const hde32s& hs) {
    return static_cast<std::uintptr_t>(static_cast<std::intptr_t>(at + 5) + static_cast<std::int32_t>(hs.imm.imm32));
}

inline constexpr std::size_t kScanChunk = 0x400000;

// Calls `f(at, bytes, n, limit)` for each chunk of `ranges`, chunks
// overlapping by `overlap` bytes so a pattern across a chunk's end is seen; a
// pattern is looked for at the starts before `limit`. False when some of it
// cannot be read (what lies there would go unseen).
template <class F>
bool Scan(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, std::size_t overlap, F f) {
    std::vector<std::uint8_t> buffer(kScanChunk + overlap);
    for (const cameraunlock::memory::Range& r : ranges) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kScanChunk) {
            const std::size_t want = std::min<std::size_t>(kScanChunk + overlap, r.end - at);
            if (want <= overlap) continue;
            if (!mem.Read(at, buffer.data(), want)) return false;
            // The last chunk of a range has nothing after it to overlap: every
            // start in it is its own (the callers stop a pattern at `n`).
            const bool last = at + want == r.end;
            f(at, buffer.data(), want, last ? want : std::min<std::size_t>(kScanChunk, want - overlap));
        }
    }
    return true;
}

// Each place `text` lies in `ranges` as a whole string: the text and its NUL,
// after a NUL or at a 4-byte boundary, where the compiler starts a literal
// (Dunia.dll keeps CFCXMainHudUI just after a pointer). Nothing when some of
// `ranges` cannot be read.
std::optional<std::vector<std::uintptr_t>> WholeStrings(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, const std::string& text);

// The first ret read straight on from `start`: n for `ret n`, 0 for `ret`.
std::optional<std::uint16_t> RetOf(const cameraunlock::memory::Memory& mem, std::uintptr_t start, std::size_t reach);

// The constant-data dwords holding one of `values`: a vtable's entries.
std::optional<std::vector<std::uintptr_t>> EntriesOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::set<std::uint32_t>& values);

// `target` and every jmp rel32 in the module's code that leads to it, through
// at most two jumps (an incremental-link thunk, a thunk to one).
std::optional<std::set<std::uint32_t>> ThunksTo(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t target);

std::string Hex(std::uintptr_t v);

}  // namespace uht::dunia::code
