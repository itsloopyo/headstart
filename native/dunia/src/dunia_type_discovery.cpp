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
constexpr std::size_t kNameLea = 0x21, kLockedNameLea = 0x8B;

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

// Far Cry 6's: mov [rsp + 8], rbx; push rdi; sub rsp, 0x20; mov rbx, [record]
// ... cmp qword [rbx], 0; jne done; call parent's getter; mov r8, rax; lea rdx,
// name; mov rcx, rbx; call.
bool LockedGetterAt(const Memory& mem, std::uintptr_t at) {
    constexpr std::array<std::uint8_t, 13> kStart = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x1D};
    constexpr std::array<std::uint8_t, 7> kUnset = {0x48, 0x83, 0x3B, 0x00, 0x75, 0x17, 0xE8};
    constexpr std::array<std::uint8_t, 6> kParent = {0x4C, 0x8B, 0xC0, 0x48, 0x8D, 0x15};
    constexpr std::array<std::uint8_t, 4> kRegister = {0x48, 0x8B, 0xCB, 0xE8};
    std::array<std::uint8_t, kLockedNameLea + 11> b{};
    if (!mem.Read(at, b.data(), b.size())) return false;
    const auto is = [&](std::size_t i, const auto& bytes) { return std::equal(bytes.begin(), bytes.end(), b.begin() + i); };
    return is(0, kStart) && is(kLockedNameLea - 14, kUnset) && is(kLockedNameLea - 3, kParent) && is(kLockedNameLea + 7, kRegister);
}

std::vector<cameraunlock::memory::Range> Data(const ModuleMap& module) {
    std::vector<cameraunlock::memory::Range> data = module.readonly;
    data.insert(data.end(), module.writable.begin(), module.writable.end());
    return data;
}

// Where each name sits with a NUL before and after it.
std::vector<std::set<std::uintptr_t>> NamesAt(const Memory& mem, const ModuleMap& module, const std::vector<std::string>& names) {
    std::size_t longest = 0;
    std::array<bool, 256> first{};
    for (const std::string& name : names) {
        longest = std::max(longest, name.size());
        first[static_cast<std::uint8_t>(name.front())] = true;
    }
    std::vector<std::set<std::uintptr_t>> at(names.size());
    Scan(mem, Data(module), longest + 2, [&](std::uintptr_t start, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = 0; i + 1 < n; ++i) {
            if (b[i] != 0 || !first[b[i + 1]]) continue;
            for (std::size_t k = 0; k < names.size(); ++k)
                // The name's own NUL is compared with it.
                if (i + 2 + names[k].size() <= n && std::memcmp(b + i + 1, names[k].c_str(), names[k].size() + 1) == 0) at[k].insert(start + i + 1);
        }
    });
    return at;
}

std::vector<Getter> FindAll(const Memory& mem, const ModuleMap& module, const std::vector<std::string>& names) {
    const std::vector<std::set<std::uintptr_t>> at = NamesAt(mem, module, names);
    std::vector<std::set<std::uintptr_t>> getters(names.size());
    Scan(mem, module.code, 7, [&](std::uintptr_t start, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            if (b[i] != 0x48 || b[i + 1] != 0x8D || b[i + 2] != 0x15) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, b + i + 3, 4);
            const std::uintptr_t lea = start + i;
            for (std::size_t k = 0; k < names.size(); ++k) {
                if (at[k].size() != 1 || lea + 7 + rel != *at[k].begin()) continue;
                if (GetterAt(mem, lea - kNameLea)) getters[k].insert(lea - kNameLea);
                else if (LockedGetterAt(mem, lea - kLockedNameLea)) getters[k].insert(lea - kLockedNameLea);
            }
        }
    });
    std::vector<Getter> out(names.size());
    for (std::size_t k = 0; k < names.size(); ++k) {
        if (at[k].size() != 1) out[k].why = "the name " + names[k] + " is in the module " + std::to_string(at[k].size()) + " times, not once";
        else if (getters[k].size() != 1) out[k].why = std::to_string(getters[k].size()) + " type getters register " + names[k] + ", not one";
        else out[k].at = *getters[k].begin();
    }
    return out;
}

}  // namespace

void ScanCode(const Memory& mem, const ModuleMap& module, std::size_t overlap,
              const std::function<void(std::uintptr_t at, const std::uint8_t* b, std::size_t n)>& visit) {
    Scan(mem, module.code, overlap, visit);
}

Getter Find(const Memory& mem, const ModuleMap& module, const std::string& name) { return FindAll(mem, module, {name}).front(); }

std::vector<Vtables> VtablesOf(const Memory& mem, const ModuleMap& module, const std::vector<std::string>& names) {
    const std::vector<Getter> getters = FindAll(mem, module, names);
    std::vector<std::set<std::uintptr_t>> tables(names.size());
    Scan(mem, Data(module), 7, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = (8 - at % 8) % 8; i + 8 <= n; i += 8) {
            std::uint64_t v = 0;
            std::memcpy(&v, b + i, 8);
            const auto slot = static_cast<std::uintptr_t>(v);
            if (!module.InCode(slot)) continue;
            const std::uintptr_t fn = Follow(mem, slot);
            for (std::size_t k = 0; k < names.size(); ++k)
                if (getters[k].at == fn) tables[k].insert(at + i - 8);
        }
    });
    std::vector<Vtables> out(names.size());
    for (std::size_t k = 0; k < names.size(); ++k) {
        out[k].at.assign(tables[k].begin(), tables[k].end());
        if (!getters[k].at) out[k].why = getters[k].why;
        else if (out[k].at.empty()) out[k].why = "no vtable holds the type getter of " + names[k];
    }
    return out;
}

}  // namespace uht::dunia::types
