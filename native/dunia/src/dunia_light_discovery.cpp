// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_light_discovery.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

#include "dunia_discovery.h"
#include "dunia_code_x64.h"

namespace uht::dunia::light {
namespace {

using code::Follow;
using code::Reg;
using code::RipRelative;
using code::Rm;

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

std::string Count(std::size_t n, const char* what) {
    return std::to_string(n) + " " + what;
}

// Every byte of `ranges`, a chunk at a time, each chunk running `overlap`
// bytes into the next so a match across the seam is seen once. A stretch that
// does not read is read a page at a time and the pages that fail are skipped.
void Scan(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, std::size_t overlap,
          const std::function<void(std::uintptr_t at, const std::uint8_t* bytes, std::size_t n)>& visit) {
    constexpr std::size_t kChunk = 0x400000;
    std::vector<std::uint8_t> buffer(kChunk + overlap);
    for (const cameraunlock::memory::Range& r : ranges) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + overlap, r.end - at);
            if (mem.Read(at, buffer.data(), want)) {
                visit(at, buffer.data(), want);
                continue;
            }
            for (std::uintptr_t page = at; page < at + std::min<std::size_t>(kChunk, want); page += 0x1000) {
                std::size_t n = std::min<std::size_t>(0x1000 + overlap, r.end - page);
                if (!mem.Read(page, buffer.data(), n)) {
                    // The next page may be the one that fails.
                    n = std::min<std::size_t>(0x1000, r.end - page);
                    if (!mem.Read(page, buffer.data(), n)) continue;
                }
                visit(page, buffer.data(), n);
            }
        }
    }
}

std::vector<cameraunlock::memory::Range> Join(const std::vector<cameraunlock::memory::Range>& a, const std::vector<cameraunlock::memory::Range>& b) {
    std::vector<cameraunlock::memory::Range> all = a;
    all.insert(all.end(), b.begin(), b.end());
    return all;
}

struct Instruction {
    std::uintptr_t at = 0;
    hde64s hs{};
    std::array<std::uint8_t, 16> bytes{};
};

// The instructions from `start` while they decode, up to `length` bytes or the
// first that ends the function (ret, or an indirect jmp the setter tail-calls
// through).
std::vector<Instruction> Decode(const cameraunlock::memory::Memory& mem, std::uintptr_t start, std::size_t length) {
    std::vector<Instruction> out;
    for (std::uintptr_t at = start; at < start + length;) {
        Instruction i;
        i.at = at;
        if (!mem.Read(at, i.bytes.data(), i.bytes.size())) break;
        if (hde64_disasm(i.bytes.data(), &i.hs) == 0 || (i.hs.flags & F_ERROR)) break;
        at += i.hs.len;
        out.push_back(i);
        if (i.hs.opcode == 0xC3 || (i.hs.opcode == 0xFF && i.hs.modrm_reg == 4)) break;
    }
    return out;
}

std::uintptr_t RipTarget(const Instruction& i) {
    return i.at + i.hs.len + static_cast<std::int32_t>(i.hs.disp.disp32);
}
std::int32_t Disp(const hde64s& hs) {
    if (hs.flags & F_DISP8) return static_cast<std::int8_t>(hs.disp.disp8);
    if (hs.flags & F_DISP32) return static_cast<std::int32_t>(hs.disp.disp32);
    return 0;
}
bool PlainMemory(const hde64s& hs) {
    return (hs.flags & F_MODRM) && hs.modrm_mod != 3 && hs.modrm_rm != 4 && !RipRelative(hs);
}

std::uintptr_t Unique(const std::set<std::uintptr_t>& found, const char* what) {
    if (found.size() != 1) Fail(Count(found.size(), what) + ", where one was needed");
    return *found.begin();
}

// The game registers its headlight parameters by name: `mov edx, offset` a few
// instructions before `lea rcx, "HeadLightParam"` (Far Cry 5 0xa20, Far Cry 6 0xa80).
std::uint32_t ParamsOffset(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    // The needle is bytes like the haystack: MSVC's std::search found nothing
    // with a char needle in uint8_t memory that memcmp said matched.
    static constexpr std::uint8_t kName[] = {0, 'H', 'e', 'a', 'd', 'L', 'i', 'g', 'h', 't', 'P', 'a', 'r', 'a', 'm', 0};
    std::set<std::uintptr_t> names;
    Scan(mem, Join(Join(module.readonly, module.writable), module.code), sizeof(kName), [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        const auto* end = b + n;
        for (const auto* p = b; (p = std::search(p, end, std::begin(kName), std::end(kName))) != end; ++p) names.insert(at + (p - b) + 1);
    });
    const std::uintptr_t name = Unique(names, "HeadLightParam names");

    std::set<std::uintptr_t> leas;
    Scan(mem, module.code, 7, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            if ((b[i] & 0xFB) != 0x48 || b[i + 1] != 0x8D || (b[i + 2] & 0xC7) != 0x05) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, b + i + 3, 4);
            if (at + i + 7 + rel == name) leas.insert(at + i);
        }
    });
    const std::uintptr_t lea = Unique(leas, "HeadLightParam registrations");

    // Decoding backwards has no single answer, so every start in the window
    // whose instructions land on the lea exactly is read, and the ones that
    // see an edx load must agree.
    std::set<std::uint32_t> offsets;
    for (std::size_t back = 5; back <= 0x30; ++back) {
        const std::vector<Instruction> run = Decode(mem, lea - back, back);
        if (run.empty() || run.back().at + run.back().hs.len != lea) continue;
        for (std::size_t k = run.size() > 6 ? run.size() - 6 : 0; k < run.size(); ++k) {
            const hde64s& hs = run[k].hs;
            if (hs.opcode == 0xBA && !hs.rex_w && !hs.rex_b) offsets.insert(hs.imm.imm32);
        }
    }
    if (offsets.size() != 1) Fail(Count(offsets.size(), "parameter offsets passed in edx before the HeadLightParam registration") + ", where one was needed");
    return *offsets.begin();
}

// The spawn reads the local player's light archetype or the other players':
// `mov r, [r + params]; jmp over; mov r, [r + params + 8]`.
std::uintptr_t Spawn(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uint32_t params) {
    std::set<std::uintptr_t> picks;
    Scan(mem, module.code, 20, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = 0; i + 16 <= n; ++i) {
            if ((b[i] & 0xFB) != 0x48 || b[i + 1] != 0x8B || (b[i + 2] & 0xC0) != 0x80 || (b[i + 2] & 7) == 4) continue;
            std::uint32_t first = 0, second = 0;
            std::memcpy(&first, b + i + 3, 4);
            if (first != params || b[i + 7] != 0xEB || b[i + 8] != 7 || std::memcmp(b + i, b + i + 9, 3) != 0) continue;
            std::memcpy(&second, b + i + 12, 4);
            if (second == params + 8) picks.insert(at + i);
        }
    });
    const std::uintptr_t pick = Unique(picks, "headlight archetype picks");
    // After int3 padding in Far Cry 5 and Far Cry 6 from Steam, after a nop in
    // Far Cry 6 from Ubisoft. The nearer start is the function's; the vtable
    // that must hold it (FindComponent) checks it.
    const std::uintptr_t start = std::max(StartBefore(mem, pick, 0x100), StartAfterNopBefore(mem, pick, 0x100));
    if (!start) Fail("the headlight archetype pick has no function start within 0x100 bytes");
    return start;
}

struct Component {
    std::uintptr_t vtable = 0, spawnSlot = 0, destroySlot = 0, release = 0;
};

// The component's release: it stores this vtable over the object first.
bool ReleaseStores(const cameraunlock::memory::Memory& mem, std::uintptr_t release, std::uintptr_t vtable) {
    const std::vector<Instruction> run = Decode(mem, release, 0x40);
    for (std::size_t k = 0; k + 1 < run.size(); ++k) {
        const hde64s& lea = run[k].hs;
        if (lea.opcode != 0x8D || !lea.rex_w || !RipRelative(lea) || RipTarget(run[k]) != vtable) continue;
        for (std::size_t j = k + 1; j < std::min(k + 3, run.size()); ++j) {
            const hde64s& st = run[j].hs;
            if (st.opcode == 0x89 && st.rex_w && st.modrm_mod == 0 && Rm(st) == 1 && Reg(st) == Reg(lea)) return true;
        }
    }
    return false;
}

// Slot 0 of a vtable holding the spawn: a deleting destructor that calls the
// component's release, then tests its flags (`test dil, 1`).
std::optional<Component> ComponentAt(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable, std::uintptr_t spawnSlot) {
    std::uintptr_t destroySlot = 0;
    if (!mem.Get(vtable, destroySlot) || !module.InCode(destroySlot)) return std::nullopt;
    const std::vector<Instruction> run = Decode(mem, Follow(mem, destroySlot), 0x20);
    for (std::size_t k = 0; k + 1 < run.size(); ++k) {
        if (run[k].hs.opcode != 0xE8) continue;
        const std::array<std::uint8_t, 4> testFlags = {0x40, 0xF6, 0xC7, 0x01};
        if (!std::equal(testFlags.begin(), testFlags.end(), run[k + 1].bytes.begin())) return std::nullopt;
        const std::uintptr_t release = Follow(mem, run[k].at + 5 + static_cast<std::int32_t>(run[k].hs.imm.imm32));
        if (!ReleaseStores(mem, release, vtable)) return std::nullopt;
        return Component{vtable, spawnSlot, destroySlot, release};
    }
    return std::nullopt;
}

Component FindComponent(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t spawn) {
    // What a vtable can hold for the spawn: the function, or a jmp thunk to it.
    std::set<std::uintptr_t> targets{spawn};
    Scan(mem, module.code, 5, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = (16 - at % 16) % 16; i + 5 <= n; i += 16) {
            if (b[i] != 0xE9) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, b + i + 1, 4);
            if (at + i + 5 + rel == spawn) targets.insert(at + i);
        }
    });
    std::map<std::uintptr_t, Component> found;
    Scan(mem, Join(module.readonly, module.writable), 0, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        for (std::size_t i = (8 - at % 8) % 8; i + 8 <= n; i += 8) {
            std::uintptr_t value = 0;
            std::memcpy(&value, b + i, sizeof(value));
            if (!targets.count(value)) continue;
            for (std::uintptr_t slot = at + i, back = 0; back < 64; ++back, slot -= 8)
                if (const auto c = ComponentAt(mem, module, slot, value)) found.emplace(c->vtable, *c);
        }
    });
    if (found.size() != 1) Fail(Count(found.size(), "flashlight component vtables") + ", where one was needed");
    return found.begin()->second;
}

// The release reads the light handle and tests the entity behind it:
// `mov r, [this + handle]; ...; cmp qword [r + entity], 0`.
std::pair<std::uint32_t, std::uint32_t> LightFields(const cameraunlock::memory::Memory& mem, std::uintptr_t release) {
    const std::vector<Instruction> run = Decode(mem, release, 0x80);
    for (std::size_t k = 0; k < run.size(); ++k) {
        const hde64s& load = run[k].hs;
        if (load.opcode != 0x8B || !load.rex_w || !PlainMemory(load) || Rm(load) == 4 || Disp(load) < 0x20) continue;
        for (std::size_t j = k + 1; j < std::min(k + 4, run.size()); ++j) {
            const hde64s& cmp = run[j].hs;
            if (cmp.opcode == 0x83 && cmp.rex_w && cmp.modrm_reg == 7 && cmp.modrm_mod == 1 && Rm(cmp) == Reg(load) &&
                cmp.imm.imm8 == 0)
                return {static_cast<std::uint32_t>(Disp(load)), static_cast<std::uint32_t>(Disp(cmp))};
        }
    }
    Fail("the flashlight component's release reads no light handle and entity");
}

// The entity matrix setter compares the four rows at entity +0x30..+0x60 with
// the ones handed in and returns when none changed; otherwise it stores them
// and tail-calls the entity's transform-changed handler through its vtable.
bool MatrixSetter(const cameraunlock::memory::Memory& mem, std::uintptr_t start) {
    const std::vector<Instruction> run = Decode(mem, start, 0x90);
    if (run.empty()) return false;
    const hde64s& last = run.back().hs;
    if (!(last.opcode == 0xFF && last.modrm_reg == 4 && last.modrm_mod == 2 && Rm(last) == 0)) return false;
    std::set<std::int32_t> compared, stored;
    for (const Instruction& i : run) {
        const hde64s& hs = i.hs;
        if (hs.opcode != 0x0F || !PlainMemory(hs) || Rm(hs) != 1) continue;
        if (hs.opcode2 == 0x28 || hs.opcode2 == 0x10) compared.insert(Disp(hs));
        if (hs.opcode2 == 0x29 || hs.opcode2 == 0x11) stored.insert(Disp(hs));
    }
    const std::set<std::int32_t> rows{0x30, 0x40, 0x50, 0x60};
    return compared == rows && stored == rows;
}

std::uintptr_t FindMatrixSetter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    // cmpeqps xmm0, [rdx+0x10]; movmskps eax, xmm0; cmp eax, 0xf: the second row's test.
    static constexpr std::uint8_t kAnchor[] = {0x0F, 0xC2, 0x42, 0x10, 0x00, 0x0F, 0x50, 0xC0, 0x83, 0xF8, 0x0F};
    std::set<std::uintptr_t> starts;
    Scan(mem, module.code, sizeof(kAnchor), [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        const auto* end = b + n;
        for (const auto* p = b; (p = std::search(p, end, std::begin(kAnchor), std::end(kAnchor))) != end; ++p) {
            const std::uintptr_t start = StartBefore(mem, at + (p - b), 0x40);
            if (start && MatrixSetter(mem, start)) starts.insert(start);
        }
    });
    return Unique(starts, "entity matrix setters");
}

}  // namespace

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    const char* stage = "headlight parameters";
    try {
        Headlight h;
        h.params = ParamsOffset(mem, module);
        stage = "headlight spawn";
        const std::uintptr_t spawn = Spawn(mem, module, h.params);
        stage = "flashlight component";
        const Component c = FindComponent(mem, module, spawn);
        h.vtable = c.vtable;
        h.spawn = c.spawnSlot;
        h.destroy = c.destroySlot;
        stage = "light handle";
        std::tie(h.handle, h.entity) = LightFields(mem, c.release);
        stage = "entity matrix setter";
        h.setMatrix = FindMatrixSetter(mem, module);
        return {h, {}};
    } catch (const std::runtime_error& e) {
        return {std::nullopt, std::string(stage) + ": " + e.what()};
    }
}

std::vector<std::string> Describe(const Headlight& h, std::uintptr_t base) {
    char line[256];
    std::snprintf(line, sizeof(line),
                  "light: HeadLightParam +0x%x; flashlight vtable RVA 0x%llx, spawn 0x%llx, destroy 0x%llx; light entity at "
                  "component +0x%x then +0x%x; entity matrix setter 0x%llx",
                  h.params, static_cast<unsigned long long>(h.vtable - base), static_cast<unsigned long long>(h.spawn - base),
                  static_cast<unsigned long long>(h.destroy - base), h.handle, h.entity,
                  static_cast<unsigned long long>(h.setMatrix - base));
    return {line};
}

}  // namespace uht::dunia::light
