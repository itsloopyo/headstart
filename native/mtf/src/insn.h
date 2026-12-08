// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <set>

// One instruction as the readers here need it, decoded with MinHook's hde32,
// or hde64 in the 64-bit build (after native/lionhead/src/code.h).
namespace uht::mtf::insn {

// The 64-bit build numbers r8 to r15 on from 8.
enum Reg { kEax = 0, kEcx, kEdx, kEbx, kEsp, kEbp, kEsi, kEdi, kR8, kR9, kR10, kR11, kR12, kR13, kR14, kR15 };

struct Insn {
    std::uintptr_t at = 0;
    unsigned len = 0;
    bool error = false;
    // The opcode; a two-byte (0F xx) opcode is 0x0F00 | xx.
    unsigned op = 0;
    bool modrm = false;
    // reg with REX.R added, and rm with REX.B added when it names a register
    // (mod 3); 0 to 15.
    int mod = 0, reg = 0, rm = 0;
    // The memory operand's registers (0 eax .. 15 r15), -1 when absent.
    int base = -1, index = -1, scale = 1;
    bool hasDisp = false;
    std::int32_t disp = 0;
    bool hasImm = false;
    std::uint32_t imm = 0;
    // 64-bit: a REX.W operand.
    bool wide = false;
    // An F3 or F2 prefix, 0 for none.
    std::uint8_t rep = 0;
    // The target of a relative call or jump.
    std::uintptr_t target = 0;
    // 64-bit: the address a [rip + disp] operand names.
    std::uintptr_t ripTarget = 0;
    bool Memory() const { return modrm && mod != 3; }
    bool Ret() const { return op == 0xC3 || op == 0xC2; }
    std::uintptr_t Next() const { return at + len; }
};

// Decodes the instruction at `at`, which the caller has checked is mapped code.
Insn Decode(std::uintptr_t at);

// Follows the general registers that hold one value (`this`) across
// `in`: a mov r, r from one of them adds r, a write to one takes it out, and
// a call takes EAX, ECX and EDX. An instruction it does not know of leaves
// them be.
void Follow(const Insn& in, std::set<int>& holding);

}  // namespace uht::mtf::insn
