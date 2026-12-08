// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image_scan.h"

#include <algorithm>
#include <cstring>

namespace uht::idt {
namespace {

constexpr std::size_t kChunk = 0x10000;
constexpr std::uint8_t kCallRel32 = 0xE8;

// Calls fn(address of chunk, bytes, count) over every readable chunk of each
// range, each chunk carrying `overlap` extra bytes so a match across a chunk
// boundary is seen once.
template <class Fn>
void ForEachChunk(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, std::size_t overlap, Fn&& fn) {
    std::vector<std::uint8_t> buffer(kChunk + overlap);
    for (const cameraunlock::memory::Range& range : ranges) {
        for (std::uintptr_t at = range.begin; at < range.end; at += kChunk) {
            std::size_t want = std::min<std::size_t>(kChunk + overlap, range.end - at);
            if (!mem.Read(at, buffer.data(), want)) {
                // A chunk that does not read whole is read page by page.
                std::size_t got = 0;
                while (got < want && mem.Read(at + got, buffer.data() + got, std::min<std::size_t>(0x1000, want - got))) got += 0x1000;
                want = std::min(got, want);
                if (!want) continue;
            }
            fn(at, buffer.data(), want);
        }
    }
}

}  // namespace

std::vector<LeaRef> RipLeaRefs(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& code,
                               const std::unordered_set<std::uintptr_t>& targets) {
    std::vector<LeaRef> out;
    ForEachChunk(mem, code, 6, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = 0; i + 7 <= n && i < kChunk; ++i) {
            // REX.W or REX.WR, 8D, ModRM with mod 00 and r/m 101: rip-relative.
            if ((b[i] != 0x48 && b[i] != 0x4C) || b[i + 1] != 0x8D || (b[i + 2] & 0xC7) != 0x05) continue;
            std::int32_t disp;
            std::memcpy(&disp, b + i + 3, 4);
            const std::uintptr_t target = at + i + 7 + static_cast<std::intptr_t>(disp);
            if (targets.count(target)) out.push_back({at + i, target});
        }
    });
    return out;
}

std::vector<CallRef> RelCallRefs(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& code,
                                 const std::unordered_set<std::uintptr_t>& targets) {
    std::vector<CallRef> out;
    ForEachChunk(mem, code, 4, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (const std::uint8_t* p = b; (p = static_cast<const std::uint8_t*>(std::memchr(p, kCallRel32, b + n - p))) != nullptr; ++p) {
            const std::size_t i = static_cast<std::size_t>(p - b);
            if (i >= kChunk || i + 5 > n) break;
            std::int32_t rel;
            std::memcpy(&rel, p + 1, 4);
            const std::uintptr_t target = at + i + 5 + static_cast<std::intptr_t>(rel);
            if (targets.count(target)) out.push_back({at + i, target});
        }
    });
    return out;
}

std::uintptr_t VtableOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name) {
    // Type descriptors are written by the runtime (their first slot is filled
    // at startup), so they sit in writable data; locators and vtables are
    // constant data.
    std::vector<cameraunlock::memory::Range> all = map.writable;
    all.insert(all.end(), map.readonly.begin(), map.readonly.end());
    for (const char* prefix : {".?AV", ".?AU"}) {
        for (std::uintptr_t text : cameraunlock::memory::FindCString(mem, all, prefix + name + "@@")) {
            const auto descriptor = static_cast<std::uint32_t>(text - 0x10 - map.base);
            std::string bytes(4, '\0');
            std::memcpy(bytes.data(), &descriptor, 4);
            for (std::uintptr_t ref : cameraunlock::memory::FindBytes(mem, map.readonly, bytes)) {
                // Locator: signature 1, offset of this vtable in the object, cd
                // offset, type descriptor, class descriptor, itself.
                const std::uintptr_t col = ref - 0x0C;
                if (mem.Or0<std::uint32_t>(col) != 1 || mem.Or0<std::uint32_t>(col + 4) != 0) continue;
                if (mem.Or0<std::uint32_t>(col + 0x14) != static_cast<std::uint32_t>(col - map.base)) continue;
                const std::uint64_t absolute = col;
                std::string slot(8, '\0');
                std::memcpy(slot.data(), &absolute, 8);
                for (std::uintptr_t s : cameraunlock::memory::FindBytes(mem, map.readonly, slot))
                    if (s % 8 == 0 && map.InCode(mem.Ptr(s + 8))) return s + 8;
            }
        }
    }
    return 0;
}

std::string RttiName(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t object) {
    const std::uintptr_t vtable = mem.Ptr(object);
    if (!map.InModule(vtable)) return {};
    const std::uintptr_t col = mem.Ptr(vtable - 8);
    if (!map.InModule(col) || mem.Or0<std::uint32_t>(col) != 1) return {};
    const std::uintptr_t descriptor = map.base + mem.Or0<std::uint32_t>(col + 0x0C);
    std::string name = mem.Ascii(descriptor + 0x10, 512);
    if (name.size() < 7 || (name.compare(0, 4, ".?AV") != 0 && name.compare(0, 4, ".?AU") != 0)) return {};
    return name.substr(4, name.size() - 6);
}

}  // namespace uht::idt
