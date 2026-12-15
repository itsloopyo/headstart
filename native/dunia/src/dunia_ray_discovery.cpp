// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_ray_discovery.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <tuple>

#include "dunia_code_x64.h"

namespace uht::dunia::ray {
namespace {

using code::Call;
using code::CallTarget;
using code::Decode;
using code::Follow;
using code::Instruction;
using code::MovReg;
using code::Reg;
using code::RipRelative;
using code::RipTarget;
using code::Rm;

// `mov dword [rsp+0x30], 0x13`: the query's seventh argument, the same at
// every call the camera makes.
constexpr std::array<std::uint8_t, 8> kAnchor = {0xC7, 0x44, 0x24, 0x30, 0x13, 0x00, 0x00, 0x00};
// How far before the anchor the filter is built (0x59 in Far Cry 5, 0x5b and
// 0x4f in Far Cry 6), how far after it the query is called, and how far after
// the call the hit list and the filter are destroyed (0x10c in Far Cry 6).
constexpr std::size_t kBack = 0xa0;
constexpr std::size_t kToCall = 0x40;
constexpr std::size_t kToDestroy = 0x300;
// How many instructions after the sights byte's load it is kept and tested
// (6 in Far Cry 5).
constexpr std::size_t kSightsReach = 8;

// A memory operand: its base register (with the SIB byte when there is one)
// and displacement. Two operands name the same place when these agree.
using Place = std::tuple<unsigned, unsigned, std::int64_t>;
std::optional<Place> Operand(const hde64s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3 || RipRelative(hs)) return std::nullopt;
    std::int64_t disp = 0;
    if (hs.flags & F_DISP8) disp = static_cast<std::int8_t>(hs.disp.disp8);
    if (hs.flags & F_DISP32) disp = static_cast<std::int32_t>(hs.disp.disp32);
    return Place{Rm(hs), (hs.flags & F_SIB) ? hs.sib : 0u, disp};
}
std::optional<Place> LeaInto(const hde64s& hs, unsigned reg) {
    if (hs.opcode != 0x8D || !hs.rex_w || Reg(hs) != reg) return std::nullopt;
    return Operand(hs);
}
Place Plus(const Place& p, std::int64_t d) { return {std::get<0>(p), std::get<1>(p), std::get<2>(p) + d}; }

// Whether the register `run[load]` loads is, within the next three
// instructions, shifted right by 0x20 and then tested against 0x7fffffff.
bool MaskedHighHalf(const std::vector<Instruction>& run, std::size_t load) {
    const unsigned reg = Reg(run[load].hs);
    for (std::size_t k = load + 1; k + 1 < run.size() && k <= load + 3; ++k) {
        const hde64s& shr = run[k].hs;
        if (shr.opcode != 0xC1 || shr.modrm_mod != 3 || shr.modrm_reg != 5 || Rm(shr) != reg) continue;
        if (shr.imm.imm8 != 0x20 || !shr.rex_w) return false;
        const hde64s& test = run[k + 1].hs;
        if (test.opcode == 0xA9) return reg == 0 && test.imm.imm32 == 0x7fffffff;
        return test.opcode == 0xF7 && test.modrm_mod == 3 && test.modrm_reg == 0 && Rm(test) == reg &&
               test.imm.imm32 == 0x7fffffff;
    }
    return false;
}

// How many bytes a store writes to its memory operand; none when `hs` is not
// a store.
std::optional<std::uint32_t> StoreWidth(const hde64s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3) return std::nullopt;
    const unsigned op = hs.opcode;
    if (op == 0x88 || (op == 0xC6 && hs.modrm_reg == 0)) return 1;
    if (op == 0x89 || (op == 0xC7 && hs.modrm_reg == 0)) return hs.rex_w ? 8u : hs.p_66 ? 2u : 4u;
    if (op != 0x0F) return std::nullopt;
    const unsigned op2 = hs.opcode2;
    if (op2 == 0x11) return hs.p_rep == 0xF3 ? 4u : hs.p_rep == 0xF2 ? 8u : 16u;  // movss, movsd, movups/movupd
    if (op2 == 0x29 || op2 == 0x2B || op2 == 0xE7 || (op2 == 0x7F && (hs.p_66 || hs.p_rep == 0xF3))) return 16;
    if (op2 == 0x13 || op2 == 0x17 || (op2 == 0xD6 && hs.p_66)) return 8;  // movlps, movhps, movq
    if (op2 == 0x7E && hs.p_66) return hs.rex_w ? 8u : 4u;                // movd/movq r/m, xmm
    return std::nullopt;
}

// How far from rcx the function at `at` writes, where it is a leaf that only
// stores to rcx and loads: the filter's constructor (Far Cry 6
// FC_m64d3d12.dll 0xa6c4b0, Far Cry 4 FC64.dll 0x4593c0: a vtable at +0,
// the mask at +8, the flags at +0xc).
std::optional<std::uint32_t> WrittenFromRcx(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    std::uint32_t extent = 0;
    for (const Instruction& i : Decode(mem, at, 0x80)) {
        const hde64s& hs = i.hs;
        const unsigned op = hs.opcode;
        if (op == 0xC3) return extent ? std::optional<std::uint32_t>(extent) : std::nullopt;
        if ((op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF)) return std::nullopt;  // a string store's length is not read
        if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3 || RipRelative(hs) || op == 0x8D) {
            if (Call(i) || op == 0xE9 || op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op == 0x0F && hs.opcode2 >= 0x80 && hs.opcode2 <= 0x8F) ||
                (op == 0xFF && hs.modrm_reg >= 2 && hs.modrm_reg <= 5))
                return std::nullopt;
            continue;
        }
        const bool load = op == 0x8B || op == 0x8A || (op == 0x0F && (hs.opcode2 == 0xB6 || hs.opcode2 == 0xB7 || hs.opcode2 == 0xBE ||
                                                                       hs.opcode2 == 0xBF || hs.opcode2 == 0x10 || hs.opcode2 == 0x28));
        if (load) continue;
        const std::optional<std::uint32_t> width = StoreWidth(hs);
        const std::optional<Place> to = Operand(hs);
        if (!width || !to || std::get<0>(*to) != 1 || std::get<1>(*to) != 0 || std::get<2>(*to) < 0) return std::nullopt;
        extent = std::max(extent, static_cast<std::uint32_t>(std::get<2>(*to)) + *width);
    }
    return std::nullopt;
}

// How much of the hit list at `hits` the game clears before the call, from
// its first byte on: two qwords in Far Cry 4, 5, 6 and Primal (`mov qword
// [rbp+0x18], 0; mov qword [rbp+0x20], 0`, FC_m64.dll 0xf3eee4). Stores are
// matched by the list's own base register: Far Cry 6's first call clears its
// second qword through rbp and its first through rsp (FC_m64d3d12.dll
// 0x12938cc), so that call counts 8 bytes and the list is sized by the other.
// 0 when nothing is stored at its first byte.
std::uint32_t Cleared(const std::vector<Instruction>& run, const Place& hits) {
    std::vector<std::pair<std::int64_t, std::uint32_t>> stores;
    for (const Instruction& i : run) {
        const std::optional<std::uint32_t> width = StoreWidth(i.hs);
        const std::optional<Place> to = width ? Operand(i.hs) : std::nullopt;
        if (!to || std::get<0>(*to) != std::get<0>(hits) || std::get<1>(*to) != std::get<1>(hits)) continue;
        const std::int64_t from = std::get<2>(*to) - std::get<2>(hits);
        if (from >= 0 && from < 2 * std::int64_t{kMaxLocal}) stores.emplace_back(from, *width);
    }
    // Only stores that run on unbroken from the first byte: a neighbouring
    // local written through the same register is not the list.
    std::sort(stores.begin(), stores.end());
    std::int64_t cleared = 0;
    for (const auto& [from, width] : stores) {
        if (from > cleared) break;
        cleared = std::max(cleared, from + width);
    }
    return static_cast<std::uint32_t>(cleared);
}

// The call after `lea rcx, [place]` in `run`, from `from` on.
std::optional<std::size_t> CallOn(const std::vector<Instruction>& run, std::size_t from, const Place& place) {
    for (std::size_t k = from; k + 1 < run.size(); ++k)
        if (LeaInto(run[k].hs, 1) == place && Call(run[k + 1])) return k + 1;
    return std::nullopt;
}

struct Chain {
    unsigned camera = 0, ignored = 0;
    std::uintptr_t owner = 0, body = 0, collider = 0;
};

// The player's collider found from the camera, as the camera update does it
// before its ray call (Far Cry 6 FC_m64d3d12.dll 0x12d9be6, Far Cry 5
// FC_m64.dll 0xf3ee39):
//   mov rcx, camera; (one unrelated instruction;) call owner
//   mov rcx, rax; xor edx, edx; call body; test rax, rax; je
//   mov rcx, rax; call collider; mov ignored, rax
std::optional<Chain> ColliderChain(const cameraunlock::memory::Memory& mem, const std::vector<Instruction>& run) {
    const auto xorEdx = [](const hde64s& hs) {
        return (hs.opcode == 0x33 || hs.opcode == 0x31) && hs.modrm_mod == 3 && Reg(hs) == 2 && Rm(hs) == 2;
    };
    const auto testRax = [](const hde64s& hs) { return hs.opcode == 0x85 && hs.rex_w && hs.modrm_mod == 3 && Reg(hs) == 0 && Rm(hs) == 0; };
    for (std::size_t k = 0; k < run.size(); ++k) {
        const hde64s& first = run[k].hs;
        if (first.opcode != 0x8B || !MovReg(first, 1, Rm(first)) || Rm(first) <= 1 || Rm(first) == 4) continue;
        std::size_t a = k + 1;
        if (a < run.size() && !Call(run[a])) ++a;
        if (a + 9 > run.size() || !Call(run[a])) continue;
        const auto& r = run;
        if (!MovReg(r[a + 1].hs, 1, 0) || !xorEdx(r[a + 2].hs) || !Call(r[a + 3]) || !testRax(r[a + 4].hs) || !(r[a + 5].hs.opcode == 0x74 || (r[a + 5].hs.opcode == 0x0F && r[a + 5].hs.opcode2 == 0x84)) ||
            !MovReg(r[a + 6].hs, 1, 0) || !Call(r[a + 7]) || r[a + 8].hs.opcode != 0x8B || !MovReg(r[a + 8].hs, Reg(r[a + 8].hs), 0))
            continue;
        Chain c;
        c.camera = Rm(first);
        c.ignored = Reg(r[a + 8].hs);
        c.owner = Follow(mem, CallTarget(r[a]));
        c.body = Follow(mem, CallTarget(r[a + 3]));
        c.collider = Follow(mem, CallTarget(r[a + 7]));
        return c;
    }
    return std::nullopt;
}

// `mov [rsp+0x28], reg`: the query's sixth argument, the collider it leaves out.
bool StoresIgnored(const hde64s& hs, unsigned reg) {
    return hs.opcode == 0x89 && hs.rex_w && Reg(hs) == reg && Operand(hs) == Place{4, 0x24, 0x28};
}

// The camera's live byte, when the function at `root` opens as a camera
// update: before its first call it tests `cmp byte [rcx+live], 0` and keeps
// its first argument in `reg` (`mov reg, rcx`).
std::optional<std::uint32_t> CameraUpdate(const cameraunlock::memory::Memory& mem, std::uintptr_t root, unsigned reg) {
    std::optional<std::uint32_t> live;
    bool kept = false;
    for (const Instruction& i : Decode(mem, root, 0x80)) {
        if (Call(i) || i.hs.opcode == 0xC3) break;
        if (!live && i.hs.opcode == 0x80 && i.hs.modrm_reg == 7 && Rm(i.hs) == 1 && i.hs.imm.imm8 == 0 && Operand(i.hs) &&
            std::get<1>(*Operand(i.hs)) == 0 && std::get<2>(*Operand(i.hs)) >= 0)
            live = static_cast<std::uint32_t>(std::get<2>(*Operand(i.hs)));
        kept = kept || MovReg(i.hs, reg, 1);
    }
    return kept ? live : std::nullopt;
}

// Whether `i` may change `reg` (any width of it, ah to bh among them), or
// leaves the straight line between a byte's load and its test. Only what is
// known to leave `reg` alone says no: a call when `reg` is one a call keeps,
// stores, compares and tests, nops, pushes, and moves, loads and arithmetic
// into another register. Anything else counts, jumps included.
bool MayChange(const Instruction& i, unsigned reg) {
    const hde64s& hs = i.hs;
    const unsigned op = hs.opcode;
    if (Call(i) || (op == 0xFF && hs.modrm_reg == 2)) return reg <= 2 || (reg >= 8 && reg <= 11);
    const bool rex = hs.flags & F_PREFIX_REX;
    const bool mem = (hs.flags & F_MODRM) && hs.modrm_mod != 3;
    // A byte form without a REX prefix names ah, ch, dh and bh as 4 to 7.
    const auto names = [&](unsigned named, bool byte) { return named == reg || (byte && !rex && named >= 4 && named <= 7 && named - 4 == reg); };
    const unsigned named = (op & 7) | (hs.rex_b << 3);
    if (op == 0x0F) {
        const unsigned op2 = hs.opcode2;
        if (op2 == 0x1F) return false;
        if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || (op2 >= 0x40 && op2 <= 0x4F)) return names(Reg(hs), false);
        if (op2 >= 0x90 && op2 <= 0x9F) return !mem && names(Rm(hs), true);
        return true;
    }
    if (op < 0x40 && (op & 7) < 6) {
        const unsigned form = op & 7;
        if (op >= 0x38) return false;
        if (form >= 4) return names(0, form == 4);
        if (form >= 2) return names(Reg(hs), form == 2);
        return !mem && names(Rm(hs), form == 0);
    }
    if (op >= 0x50 && op <= 0x57) return reg == 4;
    if (op >= 0x58 && op <= 0x5F) return named == reg || reg == 4;
    if (op == 0x90 && !hs.rex_b) return false;
    if (op >= 0x90 && op <= 0x97) return reg == 0 || named == reg;
    if (op >= 0xB0 && op <= 0xBF) return names(named, op < 0xB8);
    switch (op) {
    case 0x84: case 0x85: return false;
    case 0x88: case 0x89: case 0xC6: case 0xC7: return !mem && names(Rm(hs), op == 0x88 || op == 0xC6);
    case 0x8A: case 0x8B: case 0x8D: case 0x63: return names(Reg(hs), op == 0x8A);
    case 0x80: case 0x81: case 0x83: return hs.modrm_reg != 7 && !mem && names(Rm(hs), op == 0x80);
    case 0xF6: case 0xF7:
        if (hs.modrm_reg == 0) return false;
        if (hs.modrm_reg <= 3) return !mem && names(Rm(hs), op == 0xF6);
        return reg == 0 || reg == 2;
    default: return true;
    }
}

// A byte operation on the low byte of `reg`: spl, bpl, sil and dil need a REX
// prefix, which without one would name ah, ch, dh and bh.
bool LowByte(const hde64s& hs, unsigned reg, unsigned named) {
    return named == reg && (reg < 4 || reg > 7 || (hs.flags & F_PREFIX_REX));
}

// The registers the update keeps an owner call's result in, other than rcx:
// `call owner; mov r, rax`, with a store of rax to memory between them in Far
// Cry 5.
std::vector<unsigned> KeptOwner(const cameraunlock::memory::Memory& mem, const std::vector<std::vector<Instruction>>& parts, std::uintptr_t owner) {
    std::vector<unsigned> kept;
    for (const auto& run : parts)
        for (std::size_t k = 0; k + 1 < run.size(); ++k) {
            if (!Call(run[k]) || Follow(mem, CallTarget(run[k])) != owner) continue;
            std::size_t m = k + 1;
            const hde64s& between = run[m].hs;
            if (between.opcode == 0x89 && between.rex_w && Reg(between) == 0 && Operand(between) && m + 1 < run.size()) ++m;
            const hde64s& keep = run[m].hs;
            if (keep.opcode == 0x8B && MovReg(keep, Reg(keep), 0) && Reg(keep) != 1) kept.push_back(Reg(keep));
        }
    return kept;
}

std::vector<std::vector<Instruction>> PartsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root) {
    std::vector<std::vector<Instruction>> parts;
    for (const cameraunlock::memory::Range& r : code.Parts(root)) parts.push_back(Decode(mem, r.begin, r.end - r.begin));
    return parts;
}

// Where a `je` goes; nothing for any other instruction.
std::optional<std::uintptr_t> JumpsIfZero(const Instruction& i) {
    if (i.hs.opcode == 0x74) return i.at + i.hs.len + static_cast<std::int8_t>(i.hs.imm.imm8);
    if (i.hs.opcode == 0x0F && i.hs.opcode2 == 0x84) return i.at + i.hs.len + static_cast<std::int32_t>(i.hs.imm.imm32);
    return std::nullopt;
}

// MayChange without its stop at what only leaves the straight line or works on
// the xmm registers: jumps, and the SSE moves, arithmetic and compares.
bool Changes(const Instruction& i, unsigned reg) {
    const unsigned op = i.hs.opcode, op2 = i.hs.opcode2;
    if ((op >= 0x70 && op <= 0x7F) || op == 0xE9 || op == 0xEB) return false;
    if (op == 0x0F && ((op2 >= 0x10 && op2 <= 0x17) || op2 == 0x28 || op2 == 0x29 || op2 == 0x2E || op2 == 0x2F ||
                       (op2 >= 0x51 && op2 <= 0x5F) || (op2 >= 0x80 && op2 <= 0x8F) || op2 == 0xC6))
        return false;
    return MayChange(i, reg);
}

// The game's eye tracker, tested at `run[k]`, right after the sights byte and
// its `je` to `skip`:
//   cmp byte [r+active], 0; je skip; cmp byte [r+aim at gaze], 0; je skip
// with r last loaded from a global, `mov r, [rip+x]`.
std::optional<EyeTracker> EyeTrackerTested(const std::vector<Instruction>& run, std::size_t k, std::uintptr_t skip) {
    if (k + 3 >= run.size()) return std::nullopt;
    const auto flag = [](const hde64s& hs) -> std::optional<Place> {
        if (hs.opcode != 0x80 || hs.modrm_reg != 7 || hs.imm.imm8 != 0) return std::nullopt;
        const std::optional<Place> at = Operand(hs);
        return at && std::get<1>(*at) == 0 && std::get<2>(*at) > 0 ? at : std::nullopt;
    };
    const std::optional<Place> active = flag(run[k].hs), aim = flag(run[k + 2].hs);
    if (!active || !aim || std::get<0>(*active) != std::get<0>(*aim) || active == aim || JumpsIfZero(run[k + 1]) != skip ||
        JumpsIfZero(run[k + 3]) != skip)
        return std::nullopt;
    const unsigned reg = std::get<0>(*active);
    for (std::size_t j = k; j-- > 0;) {
        const hde64s& hs = run[j].hs;
        if (hs.opcode == 0x8B && hs.rex_w && Reg(hs) == reg && RipRelative(hs))
            return EyeTracker{RipTarget(run[j]), static_cast<std::uint32_t>(std::get<2>(*active))};
        if (Changes(run[j], reg)) return std::nullopt;
    }
    return std::nullopt;
}

struct SightsRead {
    std::uint32_t at = 0;
    std::optional<EyeTracker> eyeTracker;
};

// The owner's sights byte, read in the camera update at `root`: an owner
// call's result kept in a register other than rcx (`call owner; mov r, rax`,
// with a store of rax to memory between them in Far Cry 5), then the byte
// loaded from it, kept on the stack and tested, once in the whole update. Far
// Cry 6 (FC_m64d3d12.dll 0x12d9714) does it in a row:
//   movzx eax, byte [r+0x2afa]; mov [rsp+x], al; test al, al; je
// Far Cry 5 (FC_m64.dll 0xf3ea6d) loads it into a register a call keeps and
// tests it after a call:
//   movzx esi, byte [r+0x2a79]; mov edx, 0x1c; mov rcx, [r+0x70];
//   mov [rsp+0x60], sil; call; mov [rbp+0x328], al; test sil, sil; je
std::optional<SightsRead> Sights(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::uintptr_t owner) {
    const std::vector<std::vector<Instruction>> parts = PartsOf(mem, code, root);
    const std::vector<unsigned> kept = KeptOwner(mem, parts, owner);
    if (kept.empty()) return std::nullopt;
    std::optional<SightsRead> found;
    for (const auto& run : parts) {
        for (std::size_t k = 0; k + 3 < run.size(); ++k) {
            const hde64s& load = run[k].hs;
            if (load.opcode != 0x0F || load.opcode2 != 0xB6 || load.modrm_mod != 2 || (load.flags & F_SIB) ||
                std::find(kept.begin(), kept.end(), Rm(load)) == kept.end())
                continue;
            const unsigned reg = Reg(load);
            bool stored = false;
            std::size_t tested = 0;
            for (std::size_t j = k + 1; j + 1 < run.size() && j <= k + kSightsReach; ++j) {
                const hde64s& hs = run[j].hs;
                const std::optional<Place> to = Operand(hs);
                if (!stored && hs.opcode == 0x88 && LowByte(hs, reg, Reg(hs)) && to && std::get<0>(*to) == 4 && std::get<1>(*to) == 0x24) {
                    stored = true;
                    continue;
                }
                if (stored && hs.opcode == 0x84 && hs.modrm_mod == 3 && LowByte(hs, reg, Reg(hs)) && Rm(hs) == reg) {
                    if (JumpsIfZero(run[j + 1])) tested = j;
                    break;
                }
                if (MayChange(run[j], reg)) break;
            }
            if (!tested) continue;
            if (found) return std::nullopt;
            found = SightsRead{load.disp.disp32, EyeTrackerTested(run, tested + 2, *JumpsIfZero(run[tested + 1]))};
        }
    }
    return found;
}

// `mov rax, [rcx+d]; add rax, imm; ret`: one of the owner's components.
bool Accessor(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    const std::vector<Instruction> run = Decode(mem, at, 0x10);
    if (run.size() < 3) return false;
    const hde64s& load = run[0].hs;
    const hde64s& add = run[1].hs;
    const bool loads = load.opcode == 0x8B && load.rex_w && Reg(load) == 0 && Rm(load) == 1 && load.modrm_mod != 3 && !(load.flags & F_SIB);
    const bool adds = add.rex_w && (add.opcode == 0x05 || ((add.opcode == 0x81 || add.opcode == 0x83) && add.modrm_mod == 3 &&
                                                          add.modrm_reg == 0 && Rm(add) == 0));
    return loads && adds && run[2].hs.opcode == 0xC3;
}

// `mov byte [base+disp], 0 or 1`: its base, displacement and value.
struct FlagStore {
    unsigned base = 0;
    std::int64_t at = 0;
    std::uint8_t value = 0;
};
std::optional<FlagStore> StoresFlag(const hde64s& hs) {
    const std::optional<Place> to = Operand(hs);
    if (hs.opcode != 0xC6 || hs.modrm_reg != 0 || !to || std::get<1>(*to) != 0 || hs.imm.imm8 > 1) return std::nullopt;
    return FlagStore{std::get<0>(*to), std::get<2>(*to), hs.imm.imm8};
}

// The instructions that may end at `at` and put something in rcx, `mov rcx,
// reg` or `mov rcx, [place]`, 3 to 8 bytes long. Read backwards, each length
// is tried.
std::vector<Instruction> RcxBefore(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    std::vector<Instruction> out;
    for (std::size_t back = 3; back <= 8; ++back) {
        const std::vector<Instruction> run = Decode(mem, at - back, back);
        if (run.size() != 1 || run[0].at + run[0].hs.len != at) continue;
        const hde64s& hs = run[0].hs;
        if (MovReg(hs, 1, hs.opcode == 0x8B ? Rm(hs) : Reg(hs)) || (hs.opcode == 0x8B && hs.rex_w && Reg(hs) == 1 && Operand(hs)))
            out.push_back(run[0]);
    }
    return out;
}

// The owner's sights byte, where the update reads none of its own (Far Cry
// New Dawn): the game sets it to the same value as a byte of one of the
// owner's components, the component got from the owner by an accessor the
// update also hands the owner to. New Dawn (FC_m64.dll 0x1b65196, 0x1b65217):
//   mov rcx, [rbx+0x200]; call G; mov byte [rax+0x170], v;
//   mov rax, [rbx+0x200]; mov byte [rax+0x2ae1], v
// Far Cry 5 clears its own sights byte the same way, from a register
// (FC_m64.dll 0x1dce707):
//   mov rcx, r15; call G; mov byte [rax+0x170], 0; mov byte [r15+0x2a79], 0
// Every such call agrees on the component, its byte and the owner's byte.
std::optional<Setter> SightsSet(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, std::uintptr_t owner) {
    const std::vector<std::vector<Instruction>> parts = PartsOf(mem, code, root);
    const std::vector<unsigned> kept = KeptOwner(mem, parts, owner);
    // Calls to an accessor are matched by the address they name, the accessor
    // itself or the jmp they reach it through, not followed one by one.
    std::set<std::uintptr_t> callees;
    for (const auto& run : parts)
        for (std::size_t k = 0; k + 1 < run.size(); ++k) {
            const hde64s& hs = run[k].hs;
            if (!Call(run[k + 1]) || hs.opcode != 0x8B || std::find(kept.begin(), kept.end(), Rm(hs)) == kept.end() || !MovReg(hs, 1, Rm(hs)))
                continue;
            const std::uintptr_t raw = CallTarget(run[k + 1]);
            if (!Accessor(mem, Follow(mem, raw))) continue;
            callees.insert(raw);
            callees.insert(Follow(mem, raw));
        }
    if (callees.empty()) return std::nullopt;

    std::optional<Setter> agreed;
    bool disagree = false;
    // The owner is handed to the accessor from a register or a place a call
    // keeps (rbx, rbp, rsi, rdi, r12 to r15, or memory off one of them or
    // rsp), so the store after the call is to the same object.
    const auto keeps = [](unsigned reg) { return reg == 3 || reg == 5 || reg == 6 || reg == 7 || reg >= 12; };
    const auto at = [&](std::uintptr_t call, std::int32_t rel) {
        if (!callees.count(call + 5 + rel)) return;
        const std::vector<Instruction> run = Decode(mem, call, 0x20);
        if (run.size() < 4) return;
        const std::optional<FlagStore> beside = StoresFlag(run[1].hs);
        if (!beside || beside->base != 0) return;
        for (const Instruction& from : RcxBefore(mem, call)) {
            const hde64s& hs = from.hs;
            const std::optional<Place> place = hs.opcode == 0x8B ? Operand(hs) : std::nullopt;
            std::size_t next = 2;
            unsigned base = hs.opcode == 0x8B ? Rm(hs) : Reg(hs);
            if (place) {
                if (!keeps(std::get<0>(*place)) && std::get<0>(*place) != 4) continue;
                const hde64s& again = run[next].hs;
                if (again.opcode != 0x8B || !again.rex_w || Reg(again) != 0 || Operand(again) != place) continue;
                ++next;
                base = 0;
            } else if (!keeps(base)) {
                continue;
            }
            // The owner's byte lies past its first 0x1000 bytes (+0x2a79 in
            // Far Cry 5, +0x2ae1 in New Dawn), well past any component's.
            const std::optional<FlagStore> own = StoresFlag(run[next].hs);
            if (!own || own->base != base || own->value != beside->value || own->at < 0x1000) continue;
            const Setter s{Follow(mem, call + 5 + rel), static_cast<std::uint32_t>(beside->at), static_cast<std::uint32_t>(own->at), 1};
            if (!agreed) agreed = s;
            else if (std::tie(agreed->component, agreed->beside, agreed->sights) != std::tie(s.component, s.beside, s.sights)) disagree = true;
            else ++agreed->calls;
            return;
        }
    };
    const auto calls = [&](std::uintptr_t from, const std::uint8_t* b, std::size_t n, std::size_t limit) {
        for (std::size_t i = 0; i < limit && i + 5 <= n; ++i) {
            if (b[i] != 0xE8) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, b + i + 1, 4);
            at(from + i, rel);
        }
    };
    constexpr std::size_t kChunk = 0x100000;
    std::vector<std::uint8_t> buffer(kChunk + 4);
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t from = r.begin; from < r.end; from += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + 4, r.end - from);
            if (mem.Read(from, buffer.data(), want)) {
                calls(from, buffer.data(), want, std::min(kChunk, want));
                continue;
            }
            // A protected or uncommitted stretch: read it page by page and
            // skip only what fails, which cannot run either.
            for (std::uintptr_t page = from; page < from + std::min(kChunk, want); page += 0x1000) {
                std::size_t n = std::min<std::size_t>(0x1000 + 4, r.end - page);
                std::vector<std::uint8_t> bytes(n);
                if (!mem.Read(page, bytes.data(), n)) {
                    // The next page may be the one that fails.
                    n = std::min<std::size_t>(0x1000, r.end - page);
                    if (!mem.Read(page, bytes.data(), n)) continue;
                }
                calls(page, bytes.data(), n, std::min<std::size_t>(0x1000, n));
            }
        }
    }
    if (disagree) return std::nullopt;
    return agreed;
}

// One call the camera makes, read around its anchor; nothing when the anchor
// is not such a call.
std::optional<Query> ReadSite(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t anchor) {
    // Decoding backwards has no single answer: the longest run that lands on
    // the anchor exactly is taken, x86 falling back into step within a few
    // instructions of a wrong start.
    std::vector<Instruction> before;
    for (std::size_t back = kBack; back >= 5 && before.empty(); --back) {
        std::vector<Instruction> run = Decode(mem, anchor - back, back);
        if (!run.empty() && run.back().at + run.back().hs.len == anchor) before = std::move(run);
    }
    if (before.empty()) return std::nullopt;
    Query q;
    std::optional<Place> filter, hits;
    for (std::size_t k = 0; k < before.size(); ++k) {
        const hde64s& hs = before[k].hs;
        if (hs.opcode == 0x8B && hs.rex_w && Reg(hs) == 1 && RipRelative(hs)) q.world = RipTarget(before[k]);
        if (const auto p = LeaInto(hs, 9)) hits = p;
        // lea rcx, [filter]; (xor r8d, r8d;) mov edx, mask; call construct
        if (k >= 1 && k + 1 < before.size() && hs.opcode == 0xBA && !hs.rex_b && Call(before[k + 1])) {
            for (std::size_t j = k - 1; j + 2 >= k && j < k; --j) {
                if (const auto p = LeaInto(before[j].hs, 1)) {
                    filter = p;
                    q.mask = hs.imm.imm32;
                    q.filterConstruct = Follow(mem, CallTarget(before[k + 1]));
                    break;
                }
            }
        }
    }
    if (!q.world || !filter) return std::nullopt;

    // The hit list may be put in r9 after the anchor (Far Cry 4) as well as before it.
    const std::vector<Instruction> after = Decode(mem, anchor, kToCall + kToDestroy);
    std::size_t call = 0;
    for (; call < after.size() && !Call(after[call]) && after[call].at < anchor + kToCall; ++call)
        if (const auto p = LeaInto(after[call].hs, 9)) hits = p;
    if (!hits || call >= after.size() || !Call(after[call])) return std::nullopt;
    std::vector<Instruction> beforeCall = before;
    beforeCall.insert(beforeCall.end(), after.begin(), after.begin() + static_cast<std::ptrdiff_t>(call));
    q.hitsSize = Cleared(beforeCall, *hits);
    if (const std::optional<Chain> chain = ColliderChain(mem, before)) {
        bool stored = false;
        for (const Instruction& i : before) stored = stored || StoresIgnored(i.hs, chain->ignored);
        for (std::size_t k = 0; k < call; ++k) stored = stored || StoresIgnored(after[k].hs, chain->ignored);
        const std::uintptr_t root = code.RootOf(anchor);
        const std::optional<std::uint32_t> live = stored && root ? CameraUpdate(mem, root, chain->camera) : std::nullopt;
        if (live) {
            q.update = root;
            q.live = *live;
            q.owner = chain->owner;
            q.body = chain->body;
            q.collider = chain->collider;
        }
    }
    q.query = Follow(mem, CallTarget(after[call]));
    q.sites.insert(after[call].at + after[call].hs.len);
    const auto hitsGone = CallOn(after, call + 1, *hits);
    if (!hitsGone) return std::nullopt;
    const auto filterGone = CallOn(after, *hitsGone + 1, *filter);
    if (!filterGone) return std::nullopt;
    q.hitsDestroy = Follow(mem, CallTarget(after[*hitsGone]));
    q.filterDestroy = Follow(mem, CallTarget(after[*filterGone]));

    // The first read of the hit list after the call tests its count: the high
    // half of a qword, its top bit masked off (`mov rax, [hits+8]; shr rax,
    // 0x20; test eax, 0x7fffffff`, Far Cry 5 and 6), or the dword at +8
    // (`cmp dword [hits+8], r`, Far Cry 4). The qword form is told by its shift
    // and mask, not its place: Far Cry 6's second call builds the list from rsp
    // and reads the count from rbp, with an unrelated load before the shift.
    const Place countWord = Plus(*hits, 8);
    for (std::size_t k = call + 1; k < *hitsGone && !q.countAt; ++k) {
        const hde64s& hs = after[k].hs;
        if (hs.opcode == 0x8B && hs.rex_w && Operand(hs) && MaskedHighHalf(after, k)) {
            q.countAt = 0xc;
            break;
        }
        if (Operand(hs) != countWord) continue;
        if (hs.opcode == 0x39 && !hs.rex_w)
            q.countAt = 8;
        else
            return std::nullopt;
    }
    if (!q.countAt) return std::nullopt;

    // The hit list's destructor hands its element size on as a qword
    // (0x40 in Far Cry 6, 0x34 in Far Cry 4).
    for (const Instruction& i : Decode(mem, q.hitsDestroy, 0x50)) {
        if (i.hs.opcode == 0xC3) break;
        if (i.hs.opcode == 0xC7 && i.hs.rex_w && Operand(i.hs) && i.hs.imm.imm32 >= 0x10 && i.hs.imm.imm32 <= 0x100 &&
            i.hs.imm.imm32 % 4 == 0) {
            if (q.stride && q.stride != i.hs.imm.imm32) return std::nullopt;
            q.stride = i.hs.imm.imm32;
        }
    }
    if (!q.stride) return std::nullopt;
    if (const std::optional<std::uint32_t> filterSize = WrittenFromRcx(mem, q.filterConstruct)) q.filterSize = *filterSize;
    return q;
}

}  // namespace

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code) {
    std::vector<std::uintptr_t> anchors;
    constexpr std::size_t kChunk = 0x100000;
    std::vector<std::uint8_t> buffer(kChunk + kAnchor.size());
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kAnchor.size(), r.end - at);
            if (!mem.Read(at, buffer.data(), want)) continue;
            const auto end = buffer.begin() + static_cast<std::ptrdiff_t>(want);
            for (auto it = buffer.begin(); (it = std::search(it, end, kAnchor.begin(), kAnchor.end())) != end; ++it)
                if (static_cast<std::size_t>(it - buffer.begin()) < kChunk) anchors.push_back(at + (it - buffer.begin()));
        }
    }
    std::optional<Query> agreed;
    std::size_t sites = 0;
    for (const std::uintptr_t anchor : anchors) {
        const std::optional<Query> q = ReadSite(mem, code, anchor);
        if (!q) continue;
        ++sites;
        if (!agreed) {
            agreed = q;
            continue;
        }
        if (std::tie(q->query, q->filterConstruct, q->filterDestroy, q->hitsDestroy, q->world, q->mask, q->countAt, q->stride) !=
            std::tie(agreed->query, agreed->filterConstruct, agreed->filterDestroy, agreed->hitsDestroy, agreed->world, agreed->mask,
                     agreed->countAt, agreed->stride))
            return {std::nullopt, "the " + std::to_string(sites) + " camera ray calls name different functions"};
        agreed->sites.insert(q->sites.begin(), q->sites.end());
        agreed->hitsSize = std::max(agreed->hitsSize, q->hitsSize);
        if (!q->update) continue;
        if (agreed->update && std::tie(q->update, q->owner, q->body, q->collider, q->live) !=
                                  std::tie(agreed->update, agreed->owner, agreed->body, agreed->collider, agreed->live))
            return {std::nullopt, "two camera ray calls find the player's collider from different camera updates or chains"};
        std::tie(agreed->update, agreed->owner, agreed->body, agreed->collider, agreed->live) =
            std::tie(q->update, q->owner, q->body, q->collider, q->live);
    }
    if (!agreed) return {std::nullopt, std::to_string(anchors.size()) + " calls pass 0x13 as a seventh argument, none of them a world ray query"};
    if (!agreed->update)
        return {std::nullopt, "none of the " + std::to_string(sites) + " camera ray calls is made from a camera update that finds the player's collider"};
    char why[200];
    if (!agreed->filterSize) {
        agreed->uncastable = "the query filter's constructor is not a leaf that only writes its own object";
    } else if (agreed->hitsSize < agreed->countAt + 4) {
        std::snprintf(why, sizeof(why), "the game clears 0x%x bytes of its hit list before the call, short of the count at +0x%x",
                      agreed->hitsSize, agreed->countAt);
        agreed->uncastable = why;
    } else if (agreed->filterSize > kMaxLocal || agreed->hitsSize > kMaxLocal) {
        std::snprintf(why, sizeof(why), "the query filter (0x%x bytes) or the hit list (0x%x bytes) is larger than the 0x%x bytes the cast holds",
                      agreed->filterSize, agreed->hitsSize, kMaxLocal);
        agreed->uncastable = why;
    }
    if (const std::optional<SightsRead> read = Sights(mem, code, agreed->update, agreed->owner)) {
        agreed->sights = read->at;
        agreed->eyeTracker = read->eyeTracker;
    } else {
        agreed->setter = SightsSet(mem, module, code, agreed->update, agreed->owner);
        if (agreed->setter) agreed->sights = agreed->setter->sights;
    }
    return {agreed, {}};
}

namespace {
std::string Hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%x", v);
    return b;
}
}  // namespace

std::vector<std::string> Describe(const Query& q, std::uintptr_t base) {
    char line[320];
    std::snprintf(line, sizeof(line),
                  "ray: world ray query RVA 0x%llx from %zu camera calls, world global 0x%llx, layer mask 0x%x; filter 0x%llx / "
                  "0x%llx, hit list freed by 0x%llx, count at +0x%x, hits 0x%x apart",
                  static_cast<unsigned long long>(q.query - base), q.sites.size(), static_cast<unsigned long long>(q.world - base),
                  q.mask, static_cast<unsigned long long>(q.filterConstruct - base),
                  static_cast<unsigned long long>(q.filterDestroy - base), static_cast<unsigned long long>(q.hitsDestroy - base),
                  q.countAt, q.stride);
    char update[200];
    std::snprintf(update, sizeof(update), "ray: camera update RVA 0x%llx, live byte +0x%x; the player's collider is 0x%llx(0x%llx(0x%llx(camera), 0))",
                  static_cast<unsigned long long>(q.update - base), q.live, static_cast<unsigned long long>(q.collider - base),
                  static_cast<unsigned long long>(q.body - base), static_cast<unsigned long long>(q.owner - base));
    std::vector<std::string> out{line, update};
    out.push_back("ray: the filter's constructor writes 0x" + Hex(q.filterSize) + " bytes, the game clears 0x" + Hex(q.hitsSize) +
                  " bytes of the hit list" + (q.uncastable.empty() ? "" : "; nothing is cast: " + q.uncastable));
    if (q.setter) {
        std::snprintf(update, sizeof(update),
                      "ray: the update reads no sights byte; the owner's +0x%x is set with byte +0x%x of its component 0x%llx(owner) by %zu calls",
                      q.setter->sights, q.setter->beside, static_cast<unsigned long long>(q.setter->component - base), q.setter->calls);
        out.push_back(update);
    } else if (q.sights) {
        std::snprintf(update, sizeof(update), "ray: the update reads the owner's sights byte at +0x%x", *q.sights);
        out.push_back(update);
    } else {
        out.push_back("ray: the update reads no sights byte from the owner");
    }
    if (q.eyeTracker) {
        std::snprintf(update, sizeof(update), "ray: the update reads the game's own eye tracker from global 0x%llx, active byte +0x%x",
                      static_cast<unsigned long long>(q.eyeTracker->global - base), q.eyeTracker->active);
        out.push_back(update);
    } else {
        out.push_back("ray: the update tests no eye tracker beside a sights byte, so the game's own eye tracking, if it has any, is left on");
    }
    return out;
}

}  // namespace uht::dunia::ray
