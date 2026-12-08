// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "insn.h"

#include <algorithm>

#ifdef _WIN64
extern "C" {
#include "hde64.h"
}
using Hs = hde64s;
#define UHT_DISASM hde64_disasm
#else
extern "C" {
#include "hde32.h"
}
using Hs = hde32s;
#define UHT_DISASM hde32_disasm
#endif

namespace uht::mtf::insn {

Insn Decode(std::uintptr_t at) {
    Hs hs{};
    Insn in;
    in.at = at;
    in.len = UHT_DISASM(reinterpret_cast<const void*>(at), &hs);
    if (hs.flags & F_ERROR || in.len == 0) {
        in.error = true;
        in.len = (std::max)(in.len, 1u);
        return in;
    }
#ifdef _WIN64
    const int rexR = hs.rex_r ? 8 : 0, rexX = hs.rex_x ? 8 : 0, rexB = hs.rex_b ? 8 : 0;
    in.wide = hs.rex_w;
#else
    constexpr int rexR = 0, rexX = 0, rexB = 0;
#endif
    in.op = hs.opcode == 0x0F ? 0x0F00u | hs.opcode2 : hs.opcode;
    in.rep = hs.p_rep;
    bool rip = false;
    if (hs.flags & F_MODRM) {
        in.modrm = true;
        in.mod = hs.modrm_mod;
        in.reg = hs.modrm_reg | rexR;
        in.rm = hs.modrm_rm | (in.mod == 3 ? rexB : 0);
        if (in.mod != 3) {
            if (hs.modrm_rm == 4) {
                if (!(hs.sib_base == 5 && in.mod == 0)) in.base = hs.sib_base | rexB;
                if ((hs.sib_index | rexX) != 4) in.index = hs.sib_index | rexX;
                in.scale = 1 << hs.sib_scale;
            } else if (!(hs.modrm_rm == 5 && in.mod == 0)) {
                in.base = hs.modrm_rm | rexB;
            } else {
#ifdef _WIN64
                rip = true;
#endif
            }
        }
    } else if (in.op >= 0x50 && in.op <= 0x5F) {
        // push r / pop r: the register is in the opcode, REX.B widens it.
        in.reg = (in.op & 7) | rexB;
    } else if ((in.op >= 0xB0 && in.op <= 0xBF) || (in.op >= 0x91 && in.op <= 0x97) || (in.op >= 0x0FC8 && in.op <= 0x0FCF)) {
        // mov r, imm, xchg eax, r and bswap r: the register is in the opcode, REX.B widens it.
        in.reg = static_cast<int>(in.op & 7) | rexB;
    }
    if (hs.flags & F_DISP8) {
        in.hasDisp = true;
        in.disp = static_cast<std::int8_t>(hs.disp.disp8);
    } else if (hs.flags & F_DISP32) {
        in.hasDisp = true;
        in.disp = static_cast<std::int32_t>(hs.disp.disp32);
    }
    if (rip) in.ripTarget = at + in.len + static_cast<std::intptr_t>(in.disp);
    if (hs.flags & F_RELATIVE) {
        const std::int32_t rel = hs.flags & F_IMM8    ? static_cast<std::int8_t>(hs.imm.imm8)
                                 : hs.flags & F_IMM16 ? static_cast<std::int16_t>(hs.imm.imm16)
                                                      : static_cast<std::int32_t>(hs.imm.imm32);
        in.target = at + in.len + static_cast<std::intptr_t>(rel);
    } else if (hs.flags & F_IMM32) {
        in.hasImm = true;
        in.imm = hs.imm.imm32;
    } else if (hs.flags & F_IMM16) {
        in.hasImm = true;
        in.imm = hs.imm.imm16;
    } else if (hs.flags & F_IMM8) {
        in.hasImm = true;
        const bool widened = in.op == 0x83 || in.op == 0x6A || in.op == 0x6B;
        in.imm = widened ? static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(hs.imm.imm8))) : hs.imm.imm8;
    }
    return in;
}

namespace {

void DropWritten(const Insn& in, std::set<int>& regs) {
    const unsigned op = in.op;
    const auto drop = [&](int r) { regs.erase(r); };
    // An 8-bit operand's registers 4 to 7 are AH, CH, DH and BH.
    static const std::set<unsigned> kByteOps{0x00, 0x02, 0x08, 0x0A, 0x10, 0x12, 0x18, 0x1A, 0x20, 0x22, 0x28, 0x2A, 0x30, 0x32,
                                             0x80, 0x86, 0x88, 0x8A, 0xC0, 0xC6, 0xD0, 0xD2, 0xF6, 0xFE};
    const bool byteOp = kByteOps.count(op) || (op >= 0x0F90 && op <= 0x0F9F);
#ifdef _WIN64
    // A byte register 4 to 7 is AH to BH without a REX prefix and SPL to DIL
    // with one, which the decoder does not say: both are taken as written.
    const auto dropReg = [&](int r) { drop(r), drop(r & 3); };
    const int reg = in.reg, rm = in.rm;
    const auto dropW = [&](int r) { byteOp ? dropReg(r) : drop(r); };
#else
    const int reg = byteOp ? (in.reg & 3) : in.reg, rm = byteOp ? (in.rm & 3) : in.rm;
    const auto dropW = [&](int r) { drop(r); };
    if (op >= 0x40 && op <= 0x4F) return drop(static_cast<int>(op & 7));
#endif
    if ((op >= 0x58 && op <= 0x5F) || (op >= 0xB8 && op <= 0xBF) || (op >= 0x0FC8 && op <= 0x0FCF)) return drop(in.reg);
#ifdef _WIN64
    if (op >= 0xB0 && op <= 0xB7) return dropReg(in.reg);
#else
    if (op >= 0xB0 && op <= 0xB7) return drop(in.reg & 3);
#endif
    if (op >= 0x91 && op <= 0x97) return drop(in.reg), drop(kEax);
    if (op == 0x98 || op == 0x9F || op == 0xA0 || op == 0xA1) return drop(kEax);
    if (op == 0x99) return drop(kEdx);
    // A8 and A9 are test al/eax, imm, which write no register.
    if (op >= 0xA4 && op <= 0xA7) return drop(kEsi), drop(kEdi), drop(kEcx);  // movs, cmps
    if (op == 0xAA || op == 0xAB || op == 0xAE || op == 0xAF) return drop(kEdi), drop(kEcx);  // stos, scas
    if (op == 0xAC || op == 0xAD) return drop(kEsi), drop(kEax), drop(kEcx);  // lods
    if (op >= 0xE0 && op <= 0xE2) return drop(kEcx);
    if (op == 0x0F31 || op == 0x0FA2) return drop(kEax), drop(kEbx), drop(kEcx), drop(kEdx);
    if (!in.modrm) return;
    if (op == 0xF6 || op == 0xF7) {
        if (in.reg >= 4) return drop(kEax), drop(kEdx);
        if ((in.reg == 2 || in.reg == 3) && in.mod == 3) return dropW(rm);
        return;
    }
    if (op == 0xDF && in.mod == 3 && in.reg == 4) return drop(kEax);  // fnstsw ax
    static const std::set<unsigned> kWritesReg{0x02,   0x03,   0x0A,   0x0B,   0x12,   0x13,   0x1A,   0x1B,   0x22,   0x23,   0x2A,
                                               0x2B,   0x32,   0x33,   0x69,   0x6B,   0x8A,   0x8B,   0x8D,   0x0F2C, 0x0F2D, 0x0F50,
                                               0x0FAF, 0x0FB6, 0x0FB7, 0x0FBC, 0x0FBD, 0x0FBE, 0x0FBF, 0x0FC5, 0x0FD7};
    if (kWritesReg.count(op) || (op >= 0x0F40 && op <= 0x0F4F)) return dropW(reg);
    if (op == 0x86 || op == 0x87 || op == 0x0FC1) {
        dropW(reg);
        if (in.mod == 3) dropW(rm);
        return;
    }
    if (op == 0x0FB1) {
        drop(kEax);
        if (in.mod == 3) dropW(rm);
        return;
    }
    if (in.mod != 3) return;
    static const std::set<unsigned> kWritesRm{0x00,   0x01,   0x08,   0x09,   0x10,   0x11,   0x18,   0x19,   0x20,   0x21,   0x28,
                                              0x29,   0x30,   0x31,   0x88,   0x89,   0x8F,   0xC0,   0xC1,   0xC6,   0xC7,   0xD0,
                                              0xD1,   0xD2,   0xD3,   0x0F7E, 0x0FA4, 0x0FA5, 0x0FAB, 0x0FAC, 0x0FAD, 0x0FB3, 0x0FBB};
    if (kWritesRm.count(op) || (op >= 0x0F90 && op <= 0x0F9F)) return dropW(rm);
    if ((op == 0x80 || op == 0x81 || op == 0x83) && in.reg != 7) return dropW(rm);
    if (op == 0x0FBA && in.reg >= 5) return dropW(rm);
    if ((op == 0xFE || op == 0xFF) && in.reg <= 1) return dropW(rm);
}

}  // namespace

void Follow(const Insn& in, std::set<int>& holding) {
    constexpr unsigned kCall = 0xE8, kMovToReg = 0x8B, kMovFromReg = 0x89;
    if (in.op == kCall || (in.op == 0xFF && in.modrm && in.reg == 2)) {
        holding.erase(kEax), holding.erase(kEcx), holding.erase(kEdx);
        return;
    }
    const bool copy = in.mod == 3 && ((in.op == kMovToReg && holding.count(in.rm)) || (in.op == kMovFromReg && holding.count(in.reg)));
    const int to = in.op == kMovToReg ? in.reg : in.rm;
    DropWritten(in, holding);
    if (copy) holding.insert(to);
}

}  // namespace uht::mtf::insn
