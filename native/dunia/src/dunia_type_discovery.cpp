// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_type_discovery.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <vector>

#include "dunia_code.h"

namespace uht::dunia::types {
namespace {

using code::Follow;
using cameraunlock::memory::Memory;
using cameraunlock::memory::ModuleMap;

// The type getter from its start to where it loads the name.
constexpr std::size_t kNameLea = 0x21;

void Scan(const Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, std::size_t overlap,
          const std::function<void(std::uintptr_t at, const std::uint8_t* b, std::size_t n)>& visit) {
    constexpr std::size_t kChunk = 0x400000, kPage = 0x1000;
    std::vector<std::uint8_t> buffer(kChunk + overlap);
    for (const cameraunlock::memory::Range& r : ranges) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + overlap, r.end - at);
            if (mem.Read(at, buffer.data(), want)) {
                visit(at, buffer.data(), want);
                continue;
            }
            for (std::uintptr_t page = at; page < std::min(at + kChunk, r.end); page += kPage) {
                std::size_t n = std::min<std::size_t>(kPage + overlap, r.end - page);
                if (!mem.Read(page, buffer.data(), n)) {
                    n = std::min<std::size_t>(kPage, r.end - page);
                    if (!mem.Read(page, buffer.data(), n)) continue;
                }
                visit(page, buffer.data(), n);
            }
        }
    }
}

// push rbx; sub rsp, 0x20; cmp qword [info], 0; jne done; call parent's getter;
// lea rbx, info; mov r8, rax; mov rcx, rbx; lea rdx, name. The moves are
// encoded either way (Far Cry 5 has 49 89 c0 and 48 89 d9).
bool GetterAt(const Memory& mem, std::uintptr_t at) {
    std::array<std::uint8_t, kNameLea + 3> b{};
    if (!mem.Read(at, b.data(), b.size())) return false;
    const auto is = [&](std::size_t i, std::uint8_t x, std::uint8_t y, std::uint8_t z) { return b[i] == x && b[i + 1] == y && b[i + 2] == z; };
    return b[0] == 0x53 && b[1] == 0x48 && b[2] == 0x83 && b[3] == 0xEC && b[4] == 0x20 &&  // push rbx; sub rsp, 0x20
           b[5] == 0x48 && b[6] == 0x83 && b[7] == 0x3D && b[12] == 0 &&                    // cmp qword [rip + info], 0
           b[13] == 0x75 && b[15] == 0xE8 &&                                                // jne done; call parent
           b[20] == 0x48 && b[21] == 0x8D && b[22] == 0x1D &&                               // lea rbx, [rip + info]
           (is(27, 0x4C, 0x8B, 0xC0) || is(27, 0x49, 0x89, 0xC0)) &&                        // mov r8, rax
           (is(30, 0x48, 0x8B, 0xCB) || is(30, 0x48, 0x89, 0xD9)) &&                        // mov rcx, rbx
           b[33] == 0x48 && b[34] == 0x8D && b[35] == 0x15;                                 // lea rdx, [rip + name]
}

std::vector<cameraunlock::memory::Range> Data(const ModuleMap& module) {
    std::vector<cameraunlock::memory::Range> data = module.readonly;
    data.insert(data.end(), module.writable.begin(), module.writable.end());
    return data;
}

}  // namespace

void ScanCode(const Memory& mem, const ModuleMap& module, std::size_t overlap,
              const std::function<void(std::uintptr_t at, const std::uint8_t* b, std::size_t n)>& visit) {
    Scan(mem, module.code, overlap, visit);
}

Getter Find(const Memory& mem, const ModuleMap& module, const std::string& name) {
    const auto names = cameraunlock::memory::FindCString(mem, Data(module), name);
    if (names.size() != 1) return {std::nullopt, "the name " + name + " is in the module " + std::to_string(names.size()) + " times, not once"};

    std::set<std::uintptr_t> getters;
    Scan(mem, module.code, 7, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            if (b[i] != 0x48 || b[i + 1] != 0x8D || b[i + 2] != 0x15) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, b + i + 3, 4);
            if (at + i + 7 + rel == names.front() && GetterAt(mem, at + i - kNameLea)) getters.insert(at + i - kNameLea);
        }
    });
    if (getters.size() != 1) return {std::nullopt, std::to_string(getters.size()) + " type getters register " + name + ", not one"};
    return {*getters.begin(), {}};
}

Vtable VtableOf(const Memory& mem, const ModuleMap& module, const std::string& name) {
    const Getter getter = Find(mem, module, name);
    if (!getter.at) return {std::nullopt, getter.why};
    std::set<std::uintptr_t> tables;
    Scan(mem, Data(module), 7, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = (8 - at % 8) % 8; i + 8 <= n; i += 8) {
            std::uint64_t v = 0;
            std::memcpy(&v, b + i, 8);
            const auto slot = static_cast<std::uintptr_t>(v);
            if (module.InCode(slot) && Follow(mem, slot) == *getter.at) tables.insert(at + i - 8);
        }
    });
    if (tables.size() != 1) return {std::nullopt, std::to_string(tables.size()) + " vtables hold the type getter of " + name + ", not one"};
    return {*tables.begin(), {}};
}

}  // namespace uht::dunia::types
