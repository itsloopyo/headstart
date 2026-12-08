// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_code_x86.h"

#include <cstdio>
#include <cstring>

namespace uht::dunia::code {

std::optional<std::vector<std::uintptr_t>> WholeStrings(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, const std::string& text) {
    std::vector<std::uint8_t> whole(text.size() + 2, 0);
    std::memcpy(whole.data() + 1, text.data(), text.size());
    std::vector<std::uintptr_t> out;
    const bool read = Scan(mem, ranges, whole.size(), [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n, std::size_t limit) {
        for (std::size_t i = 0; i < limit && i + whole.size() <= n; ++i)
            if (b[i + 1] == whole[1] && (b[i] == 0 || (at + i + 1) % 4 == 0) && std::memcmp(b + i + 1, whole.data() + 1, whole.size() - 1) == 0)
                out.push_back(at + i + 1);
    });
    if (!read) return std::nullopt;
    return out;
}

std::optional<std::uint16_t> RetOf(const cameraunlock::memory::Memory& mem, std::uintptr_t start, std::size_t reach) {
    hde32s hs{};
    for (std::uintptr_t at = start; at < start + reach && DecodeAt(mem, at, hs); at += hs.len) {
        if (hs.opcode == 0xC3) return std::uint16_t{0};
        if (hs.opcode == 0xC2) return hs.imm.imm16;
    }
    return std::nullopt;
}

std::optional<std::vector<std::uintptr_t>> EntriesOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::set<std::uint32_t>& values) {
    std::vector<std::uintptr_t> out;
    std::vector<cameraunlock::memory::Range> aligned;
    for (const cameraunlock::memory::Range& r : module.readonly) aligned.push_back({(r.begin + 3) & ~std::uintptr_t{3}, r.end});
    const bool read = Scan(mem, aligned, 0, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t, std::size_t limit) {
        for (std::size_t i = 0; i + 4 <= limit; i += 4) {
            std::uint32_t v = 0;
            std::memcpy(&v, b + i, 4);
            if (values.count(v)) out.push_back(at + i);
        }
    });
    if (!read) return std::nullopt;
    return out;
}

std::optional<std::set<std::uint32_t>> ThunksTo(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t target) {
    std::set<std::uint32_t> out{static_cast<std::uint32_t>(target)};
    for (int round = 0; round < 2; ++round) {
        std::set<std::uint32_t> more;
        const bool read = Scan(mem, module.code, 5, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n, std::size_t limit) {
            for (std::size_t i = 0; i < limit && i + 5 <= n; ++i) {
                if (b[i] != 0xE9) continue;
                std::int32_t rel = 0;
                std::memcpy(&rel, b + i + 1, 4);
                if (out.count(static_cast<std::uint32_t>(static_cast<std::intptr_t>(at + i + 5) + rel)))
                    more.insert(static_cast<std::uint32_t>(at + i));
            }
        });
        if (!read) return std::nullopt;
        const std::size_t before = out.size();
        out.insert(more.begin(), more.end());
        if (out.size() == before) break;
    }
    return out;
}

std::string Hex(std::uintptr_t v) {
    char b[24];
    std::snprintf(b, sizeof(b), "0x%zx", static_cast<std::size_t>(v));
    return b;
}

}  // namespace uht::dunia::code
