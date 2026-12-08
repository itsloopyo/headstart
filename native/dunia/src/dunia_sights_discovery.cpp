// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_sights_discovery.h"

#include <algorithm>
#include <array>
#include <cstdio>

#include "dunia_code_x64.h"

namespace uht::dunia::sights {
namespace {

using code::Follow;
using code::Instruction;
using code::MovReg;
using code::Reg;
using code::Rm;

// How far the pick's function is read, from its start, for the test.
constexpr std::size_t kMaxFunction = 0x200;

std::optional<Instruction> DecodeAt(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    std::array<std::uint8_t, 16> bytes{};
    Instruction i;
    i.at = at;
    if (!mem.Read(at, bytes.data(), bytes.size())) return std::nullopt;
    if (hde64_disasm(bytes.data(), &i.hs) == 0 || (i.hs.flags & F_ERROR)) return std::nullopt;
    return i;
}

// `count` instructions read straight on from `at`; fewer when one does not decode.
std::vector<Instruction> Decode(const cameraunlock::memory::Memory& mem, std::uintptr_t at, std::size_t count) {
    std::vector<Instruction> out;
    while (out.size() < count) {
        const std::optional<Instruction> i = DecodeAt(mem, at);
        if (!i) break;
        out.push_back(*i);
        at += i->hs.len;
    }
    return out;
}

bool Call(const hde64s& hs) { return hs.opcode == 0xE8; }
std::uintptr_t Next(const Instruction& i) { return i.at + i.hs.len; }
std::uintptr_t Target(const Instruction& i) {
    const std::int64_t rel = (i.hs.flags & F_IMM8) ? static_cast<std::int8_t>(i.hs.imm.imm8) : static_cast<std::int32_t>(i.hs.imm.imm32);
    return static_cast<std::uintptr_t>(static_cast<std::int64_t>(Next(i)) + rel);
}

// `[base + disp]` with no index: its base and displacement.
std::optional<std::pair<unsigned, std::int64_t>> BaseDisp(const hde64s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 0 || hs.modrm_mod == 3 || (hs.flags & F_SIB)) return std::nullopt;
    const std::int64_t disp = hs.modrm_mod == 1 ? static_cast<std::int8_t>(hs.disp.disp8) : static_cast<std::int32_t>(hs.disp.disp32);
    return std::pair{Rm(hs), disp};
}

// `movss xmm<n>, [rax + 4n]` for n = 0, 1, 2: the three floats of the
// offset the weapon's call returned.
bool LoadsOffset(const std::vector<Instruction>& run, std::size_t from) {
    for (unsigned n = 0; n < 3; ++n) {
        const hde64s& hs = run[from + n].hs;
        const auto place = BaseDisp(hs);
        const bool plain = n == 0 && (hs.flags & F_MODRM) && hs.modrm_mod == 0 && hs.modrm_rm == 0 && !(hs.flags & F_SIB) && !hs.rex_b;
        if (hs.p_rep != 0xF3 || hs.opcode != 0x0F || hs.opcode2 != 0x10 || Reg(hs) != n || !(plain || (place && *place == std::pair{0u, std::int64_t{4 * n}})))
            return false;
    }
    return true;
}

// `addss xmm<n>, [base + d + 4n]` for n = 0, 1, 2 at `at`: the base, the
// pick's own `this`, or nothing.
std::optional<unsigned> AddsOffset(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    const std::vector<Instruction> run = Decode(mem, at, 3);
    if (run.size() != 3) return std::nullopt;
    std::optional<std::pair<unsigned, std::int64_t>> first;
    for (unsigned n = 0; n < 3; ++n) {
        const hde64s& hs = run[n].hs;
        const auto place = BaseDisp(hs);
        if (hs.p_rep != 0xF3 || hs.opcode != 0x0F || hs.opcode2 != 0x58 || Reg(hs) != n || !place) return std::nullopt;
        if (!first) first = place;
        if (*place != std::pair{first->first, first->second + 4 * n}) return std::nullopt;
    }
    return first->first;
}

// `mov rax, [rcx+holder]; add rax, offset; ret`: a block of the pawn's, its
// holder and offset.
std::optional<std::pair<std::uint32_t, std::uint32_t>> Accessor(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    const std::vector<Instruction> run = Decode(mem, at, 3);
    if (run.size() < 3) return std::nullopt;
    const hde64s& load = run[0].hs;
    const hde64s& add = run[1].hs;
    const auto holder = BaseDisp(load);
    const bool loads = load.opcode == 0x8B && load.rex_w && Reg(load) == 0 && holder && holder->first == 1 && holder->second >= 0;
    const bool adds = add.rex_w && (add.opcode == 0x05 || ((add.opcode == 0x81 || add.opcode == 0x83) && add.modrm_mod == 3 &&
                                                          add.modrm_reg == 0 && Rm(add) == 0));
    if (!loads || !adds || run[2].hs.opcode != 0xC3) return std::nullopt;
    const std::int32_t offset = (add.flags & F_IMM8) ? static_cast<std::int8_t>(add.imm.imm8) : static_cast<std::int32_t>(add.imm.imm32);
    if (offset < 0) return std::nullopt;
    return std::pair{static_cast<std::uint32_t>(holder->second), static_cast<std::uint32_t>(offset)};
}

struct Test {
    std::uintptr_t at = 0;
    std::uint32_t byte = 0;
    unsigned self = 0;  // the register the merge adds the pick's own offset from
};

// The test at `at`, when it is `cmp byte [rax+d], 0; je hip; call ironsight`,
// the three loads and a jmp to the three adds.
std::optional<Test> TestAt(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    const std::vector<Instruction> run = Decode(mem, at, 7);
    if (run.size() != 7) return std::nullopt;
    const hde64s& cmp = run[0].hs;
    const auto place = BaseDisp(cmp);
    if (cmp.opcode != 0x80 || cmp.modrm_reg != 7 || cmp.imm.imm8 != 0 || !place || place->first != 0 || place->second <= 0) return std::nullopt;
    const hde64s& je = run[1].hs;
    if (!(je.opcode == 0x74 || (je.opcode == 0x0F && je.opcode2 == 0x84)) || !Call(run[2].hs) || !LoadsOffset(run, 3)) return std::nullopt;
    const hde64s& jmp = run[6].hs;
    if (jmp.opcode != 0xEB && jmp.opcode != 0xE9) return std::nullopt;
    const std::optional<unsigned> self = AddsOffset(mem, Target(run[6]));
    if (!self) return std::nullopt;
    return Test{at, static_cast<std::uint32_t>(place->second), *self};
}

// The pick around `test`, read from its function's start: `this` kept in the
// register the merge adds from, before the first call, which is the pawn's;
// the pawn kept in a register; and the call just before the test handing that
// register to the block's accessor, with nothing after it but moves and leas
// into registers other than rax.
std::optional<Pick> PickOf(const cameraunlock::memory::Memory& mem, std::uintptr_t root, const Test& test) {
    Pick p;
    p.function = root;
    p.test = test.at;
    p.at = test.byte;
    bool self = false;
    std::optional<unsigned> pawn;
    std::optional<std::size_t> lastCall;
    std::vector<Instruction> run;
    for (std::uintptr_t at = root; at < test.at;) {
        const std::optional<Instruction> i = DecodeAt(mem, at);
        if (!i || at >= root + kMaxFunction || i->hs.opcode == 0xC3) return std::nullopt;
        run.push_back(*i);
        at = Next(*i);
    }
    if (run.empty() || Next(run.back()) != test.at) return std::nullopt;
    for (std::size_t k = 0; k < run.size(); ++k) {
        const hde64s& hs = run[k].hs;
        if (!p.pawn) {
            if (!Call(hs)) continue;
            // `mov self, rcx` just before: the pawn getter is handed `this`.
            self = k > 0 && MovReg(run[k - 1].hs, test.self, 1);
            if (!self || k + 1 >= run.size()) return std::nullopt;
            p.pawn = Follow(mem, Target(run[k]));
            // mov pawn, rax, either encoding (Primal's is 0x89)
            const hde64s& keep = run[k + 1].hs;
            const unsigned to = keep.opcode == 0x8B ? Reg(keep) : Rm(keep);
            if (!MovReg(keep, to, 0) || to == 0 || to == 1 || to == test.self) return std::nullopt;
            pawn = to;
            continue;
        }
        if (Call(hs)) lastCall = k;
    }
    if (!lastCall || *lastCall == 0 || !MovReg(run[*lastCall - 1].hs, 1, *pawn)) return std::nullopt;
    for (std::size_t k = *lastCall + 1; k < run.size(); ++k) {
        const hde64s& hs = run[k].hs;
        const bool intoOther = hs.rex_w && (((hs.opcode == 0x8D || hs.opcode == 0x8B) && Reg(hs) != 0) ||
                                            (hs.opcode == 0x89 && hs.modrm_mod == 3 && Rm(hs) != 0));
        if (!intoOther) return std::nullopt;
    }
    p.block = Follow(mem, Target(run[*lastCall]));
    const auto accessor = Accessor(mem, p.block);
    if (!accessor) return std::nullopt;
    std::tie(p.holder, p.offset) = *accessor;
    return p;
}

}  // namespace

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code) {
    std::vector<Test> tests;
    const auto look = [&](std::uintptr_t from, const std::uint8_t* b, std::size_t n, std::size_t limit) {
        for (std::size_t i = 0; i < limit && i + 1 < n; ++i) {
            // cmp byte [rax+disp32 or disp8], imm8
            if (b[i] != 0x80 || (b[i + 1] != 0xB8 && b[i + 1] != 0x78)) continue;
            if (const std::optional<Test> t = TestAt(mem, from + i)) tests.push_back(*t);
        }
    };
    constexpr std::size_t kChunk = 0x100000;
    std::vector<std::uint8_t> buffer(kChunk + 1);
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + 1, r.end - at);
            if (mem.Read(at, buffer.data(), want)) {
                look(at, buffer.data(), want, std::min(kChunk, want));
                continue;
            }
            // A protected or uncommitted stretch: read it page by page and
            // skip only what fails, which cannot run either.
            for (std::uintptr_t page = at; page < at + std::min(kChunk, want); page += 0x1000) {
                std::size_t n = std::min<std::size_t>(0x1000 + 1, r.end - page);
                std::vector<std::uint8_t> bytes(n);
                if (!mem.Read(page, bytes.data(), n)) {
                    // The next page may be the one that fails.
                    n = std::min<std::size_t>(0x1000, r.end - page);
                    if (!mem.Read(page, bytes.data(), n)) continue;
                }
                look(page, bytes.data(), n, std::min<std::size_t>(0x1000, n));
            }
        }
    }
    if (tests.size() != 1)
        return {std::nullopt, std::to_string(tests.size()) + " tests pick the eye's offset from a weapon's ironsight and hip offsets, not one"};
    const Test& test = tests.front();
    const std::uintptr_t root = code.RootOf(test.at);
    if (!root) return {std::nullopt, "the eye offset's pick is in no function the module's unwind data names"};
    const std::optional<Pick> pick = PickOf(mem, root, test);
    if (!pick) return {std::nullopt, "the eye offset's pick does not read its byte from a block of the pawn its function asks for"};
    return {pick, {}};
}

std::vector<std::string> Describe(const Pick& p, std::uintptr_t base) {
    char line[256];
    std::snprintf(line, sizeof(line),
                  "sights: the eye offset's pick RVA 0x%llx tests byte +0x%x of 0x%llx(0x%llx(component)), [pawn+0x%x]+0x%x, at RVA 0x%llx",
                  static_cast<unsigned long long>(p.function - base), p.at, static_cast<unsigned long long>(p.block - base),
                  static_cast<unsigned long long>(p.pawn - base), p.holder, p.offset, static_cast<unsigned long long>(p.test - base));
    return {line};
}

}  // namespace uht::dunia::sights
