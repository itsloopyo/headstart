// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_state_discovery.h"

#include <cstdio>
#include <cstring>
#include <set>
#include <tuple>

#include "dunia_code_x64.h"
#include "dunia_type_discovery.h"

namespace uht::dunia::state {
namespace {

using code::Call;
using code::CallTarget;
using code::Follow;
using code::Instruction;
using code::MovReg;
using code::Reg;
using code::RipRelative;
using code::RipTarget;
using code::Rm;
using cameraunlock::memory::Memory;
using cameraunlock::memory::ModuleMap;

constexpr char kName[] = "CFCXGRStateEditorPvPInRound";
constexpr unsigned kRax = 0, kRcx = 1, kRdx = 2;
// How far after the getter's call the state's type is compared.
constexpr std::size_t kMaxAsk = 0x40;

// `mov to, [from + disp]`, 64 bits wide: the displacement.
std::optional<std::uint32_t> Load(const hde64s& hs, unsigned to, unsigned from) {
    if (hs.opcode != 0x8B || !hs.rex_w || !(hs.flags & F_MODRM) || (hs.flags & F_SIB)) return std::nullopt;
    if (Reg(hs) != to || Rm(hs) != from) return std::nullopt;
    if (hs.modrm_mod == 1) return hs.disp.disp8;
    if (hs.modrm_mod == 2) return hs.disp.disp32;
    return std::nullopt;
}

// mov rax, [rcx + holder]; test rax, rax; je end; mov rax, [rax + rules]; ret,
// `end` being a ret: that one, or one of its own after it (Far Cry 5).
bool ReadRules(const Memory& mem, std::uintptr_t fn, PvpRound& out) {
    const auto i = code::Decode(mem, fn, 0x20);
    if (i.size() < 5) return false;
    const auto holder = Load(i[0].hs, kRax, kRcx), rules = Load(i[3].hs, kRax, kRax);
    const bool test = i[1].hs.opcode == 0x85 && i[1].hs.rex_w && i[1].hs.modrm == 0xC0;
    std::uint8_t end = 0;
    const bool je = i[2].hs.opcode == 0x74 && mem.Read(i[2].at + 2 + i[2].hs.imm.imm8, &end, 1) && end == 0xC3;
    if (!holder || !test || !je || !rules || i[4].hs.opcode != 0xC3) return false;
    out.holder = *holder;
    out.rules = *rules;
    return true;
}

// The state is the first thing read from the rules, before any call.
bool ReadState(const Memory& mem, std::uintptr_t fn, PvpRound& out) {
    for (const Instruction& i : code::Decode(mem, fn, 0x20)) {
        if (Call(i)) return false;
        if (const auto state = Load(i.hs, kRcx, kRcx)) {
            out.state = *state;
            return true;
        }
    }
    return false;
}

// The question from the call to the getter on: each step in the order its
// values need.
std::optional<PvpRound> AskAt(const Memory& mem, const ModuleMap& module, std::uintptr_t call, std::uintptr_t getter) {
    PvpRound out;
    out.getter = getter;
    std::optional<unsigned> type;  // holds what the getter returned
    std::optional<unsigned> wanted;  // holds the type to compare with
    int step = 0;
    const auto run = code::Decode(mem, call, kMaxAsk);
    for (std::size_t k = 1; k < run.size(); ++k) {
        const Instruction& i = run[k];
        const hde64s& hs = i.hs;
        if (step < 2 && !type && hs.rex_w && hs.modrm_mod == 3 &&
            ((hs.opcode == 0x8B && Rm(hs) == kRax) || (hs.opcode == 0x89 && Reg(hs) == kRax))) {
            type = hs.opcode == 0x8B ? Reg(hs) : Rm(hs);
        } else if (step == 0 && hs.opcode == 0x8B && hs.rex_w && RipRelative(hs) && Reg(hs) == kRcx) {
            out.game = RipTarget(i);
            step = 1;
        } else if (step == 1 && Call(i)) {
            if (!type || !ReadRules(mem, Follow(mem, CallTarget(i)), out)) return std::nullopt;
            step = 2;
        } else if (step == 2 && MovReg(hs, kRcx, kRax)) {
            step = 3;
        } else if ((step == 2 || step == 3) && hs.opcode == 0x8D && Reg(hs) == kRdx) {
            continue;
        } else if (step == 3 && Call(i)) {
            if (!ReadState(mem, Follow(mem, CallTarget(i)), out)) return std::nullopt;
            step = 4;
        } else if (step == 4 && !wanted && hs.opcode == 0x8B && !hs.rex_w && (hs.flags & F_MODRM) && hs.modrm_mod == 1 && Rm(hs) == *type) {
            wanted = Reg(hs);
        } else if (step == 4 && wanted && hs.opcode == 0x39 && !hs.rex_w && hs.modrm_mod == 0 && Rm(hs) == kRax && Reg(hs) == *wanted) {
            if (!module.InModule(out.game)) return std::nullopt;
            return out;
        } else {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

}  // namespace

Result Discover(const Memory& mem, const ModuleMap& module) {
    const types::Getter type = types::Find(mem, module, kName);
    if (!type.at) return {std::nullopt, type.why};
    const std::uintptr_t getter = *type.at;

    // A call, then `mov rcx, [rip + game]` at once or one register move later.
    std::set<std::uintptr_t> calls;
    types::ScanCode(mem, module, 15, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
        const auto game = [&](std::size_t i) { return b[i] == 0x48 && b[i + 1] == 0x8B && b[i + 2] == 0x0D; };
        for (std::size_t i = 0; i + 15 <= n; ++i) {
            if (b[i] != 0xE8 || !(game(i + 5) || game(i + 8))) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, b + i + 1, 4);
            const std::uintptr_t target = at + i + 5 + rel;
            if (module.InCode(target) && Follow(mem, target) == getter) calls.insert(at + i);
        }
    });
    std::optional<PvpRound> found;
    for (const std::uintptr_t call : calls) {
        const auto ask = AskAt(mem, module, call, getter);
        if (!ask) continue;
        const auto key = [](const PvpRound& p) { return std::tuple(p.game, p.holder, p.rules, p.state); };
        if (found && key(*found) != key(*ask)) return {std::nullopt, "the game asks for its state in two different ways"};
        found = ask;
    }
    if (!found) return {std::nullopt, "none of the " + std::to_string(calls.size()) + " calls for the PvP round's type compares it with the state the game is in"};
    return {found, {}};
}

std::vector<std::string> Describe(const PvpRound& p, std::uintptr_t base) {
    char b[200];
    std::snprintf(b, sizeof(b), "pvp: the state is [[[[0x%llx] + 0x%x] + 0x%x] + 0x%x]; a PvP round's type getter is at 0x%llx",
                  static_cast<unsigned long long>(p.game - base), p.holder, p.rules, p.state, static_cast<unsigned long long>(p.getter - base));
    return {b};
}

Round Read(const Memory& mem, const PvpRound& p) {
    const auto next = [&](std::uintptr_t at) {
        std::uintptr_t v = 0;
        return mem.Read(at, &v, sizeof(v)) ? v : 0;
    };
    std::uintptr_t at = next(p.game);
    for (const std::uint32_t offset : {p.holder, p.rules, p.state, 0u}) {
        if (!at) return Round::Unknown;
        at = next(at + offset);
    }
    // `at` is the state's vtable.
    const std::uintptr_t getter = at ? next(at + sizeof(std::uintptr_t)) : 0;
    if (!getter) return Round::Unknown;
    return Follow(mem, getter) == p.getter ? Round::Yes : Round::No;
}

}  // namespace uht::dunia::state
