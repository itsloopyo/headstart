// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "discovery.h"
#include "walk_x64.h"

// How the discovery reads a function: as one run of instructions, by the shapes of the few it looks for.
namespace uht::respawn::shapes {

using source::x64::Insn;

inline constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4, kR8 = 8;
// The general registers a call may change in the Microsoft x64 convention.
inline constexpr int kCallClobbered[] = {kRax, kRcx, kRdx, kR8, 9, 10, 11};

inline std::string Hex(std::uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%X", v);
    return buf;
}

// The instructions from `at` up to the int3 padding MSVC puts after a
// function, or `limit` bytes. Read as one run whatever the branches do, which
// suits the plain functions read here. Code that does not decode ends the run:
// a callee scanned for a shape may hold a jump table.
inline std::vector<Insn> Linear(const Image& image, Va at, std::uint32_t limit) {
    std::vector<Insn> out;
    for (Va p = at; p < at + limit && image.InCode(p);) {
        if (image.Read<std::uint8_t>(p) == 0xCC) break;
        std::optional<Insn> i;
        try {
            i = source::x64::Decode(image, p);
        } catch (const std::runtime_error&) {
            break;
        }
        out.push_back(*i);
        p = i->next;
    }
    return out;
}

inline bool DirectCall(const Insn& i) { return i.opcode == 0xE8; }
inline Va Target(const Insn& i) { return i.next + static_cast<Va>(i.imm); }
inline bool IndirectCall(const Insn& i) { return i.opcode == 0xFF && i.reg == 2; }
inline bool Call(const Insn& i) { return DirectCall(i) || IndirectCall(i); }
inline bool Jmp(const Insn& i) { return i.opcode == 0xE9; }
// jnz, short or near.
inline bool Jnz(const Insn& i) { return i.opcode == 0x75 || (i.opcode == 0x0F && i.opcode2 == 0x85); }
// A memory operand on a plain register: not rip, not the stack.
inline bool PlainBase(const Insn& i) { return i.base >= 0 && i.base < 16 && i.base != kRsp; }
// lea r64, [base + disp] with a plain register base.
inline bool LeaOff(const Insn& i, int reg) {
    return i.opcode == 0x8D && i.rexW && i.reg == reg && i.Memory() && PlainBase(i) && i.index == Insn::kNone;
}
// lea r, [rip + disp] reaching `target`.
inline bool LeaRip(const Insn& i, Va target) { return i.opcode == 0x8D && i.RipRelative() && i.RipTarget() == target; }
// mov [mem], r64.
inline bool StoreQword(const Insn& i) { return i.opcode == 0x89 && i.rexW && i.Memory(); }
// movq [mem], xmm: two floats at once.
inline bool StoreTwoFloats(const Insn& i) { return i.opcode == 0x0F && i.opcode2 == 0xD6 && i.prefix66 && i.Memory(); }
// mov r8d, imm32.
inline bool MovR8dImm(const Insn& i) { return i.opcode == 0xB8 + (kR8 & 7) && i.reg == kR8 && !i.rexW; }
// sub rsp, imm8.
inline bool SubRsp(const Insn& i) { return i.opcode == 0x83 && i.mod == 3 && i.rm == kRsp && i.reg == 5; }
// cmp byte [base + disp], 0.
inline bool CmpByteZero(const Insn& i, int base) {
    return i.opcode == 0x80 && i.reg == 7 && i.Memory() && i.base == base && i.imm == 0;
}
// mov r64, r64 in either encoding: {destination, source}.
inline std::optional<std::pair<int, int>> Copy(const Insn& i) {
    if (!i.rexW || !i.modrm || i.mod != 3) return std::nullopt;
    if (i.opcode == 0x8B) return std::make_pair(i.reg, i.rm);
    if (i.opcode == 0x89) return std::make_pair(i.rm, i.reg);
    return std::nullopt;
}
// The general register an instruction writes as its first operand, for the
// shapes BuildRenderView's run has; -1 for none.
inline int Written(const Insn& i) {
    if (i.opcode == 0x8B || i.opcode == 0x8D || i.opcode == 0x33 || i.opcode == 0x03 || i.opcode == 0x2B) return i.reg;
    if ((i.opcode == 0x31 || i.opcode == 0x89 || i.opcode == 0x01 || i.opcode == 0x29) && i.mod == 3) return i.rm;
    if (i.opcode >= 0xB8 && i.opcode <= 0xBF) return i.reg;
    return -1;
}
// An SSE load (movss, movups and kin) of an xmm register from memory, and a store.
inline bool XmmLoad(const Insn& i) { return i.opcode == 0x0F && i.opcode2 == 0x10 && i.Memory(); }
inline bool XmmStore(const Insn& i) { return i.opcode == 0x0F && (i.opcode2 == 0x11 || i.opcode2 == 0x29) && i.Memory(); }

// A mov of 32 bits between memory and a register that is not an xmm.
inline bool Load32(const Insn& i) { return i.opcode == 0x8B && !i.rexW && !i.prefix66 && i.Memory(); }
inline bool Store32(const Insn& i) { return i.opcode == 0x89 && !i.rexW && !i.prefix66 && i.Memory(); }

// The first call in code[from, to), when that call is a direct one.
inline std::optional<std::size_t> FirstCallIsDirect(const std::vector<Insn>& code, std::size_t from, std::size_t to) {
    for (std::size_t n = from; n < code.size() && n < to; ++n) {
        if (DirectCall(code[n])) return n;
        if (IndirectCall(code[n])) return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace uht::respawn::shapes
