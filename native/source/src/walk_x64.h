// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#ifdef _WIN64

#include <cstdint>

#include "image.h"

// One x64 instruction as the 64-bit discovery reads it: hde64's decoding with
// the REX bits folded into register numbers (0 rax, 1 rcx, 2 rdx, 3 rbx,
// 4 rsp, 5 rbp, 6 rsi, 7 rdi, 8 to 15 r8 to r15).
namespace uht::source::x64 {

struct Insn {
    static constexpr int kNone = -1;
    static constexpr int kRip = 16;

    Va at = 0;
    Va next = 0;
    std::uint8_t opcode = 0;   // the first opcode byte; 0x0F for a two-byte one
    std::uint8_t opcode2 = 0;  // the second, after 0x0F
    bool rexW = false;
    bool prefix66 = false;
    bool prefixF3 = false;
    bool modrm = false;
    std::uint8_t mod = 0;
    int reg = 0;  // ModRM.reg, extended; for B8+r and the like, the register in the opcode
    int rm = 0;   // ModRM.rm, extended: the register when mod == 3
    // The memory operand when mod != 3.
    int base = kNone;
    int index = kNone;
    std::int32_t disp = 0;
    bool hasImm = false;
    std::int64_t imm = 0;  // sign-extended where the encoding extends it
    std::uint32_t imm32 = 0;  // as encoded, for 32-bit immediates

    bool Memory() const { return modrm && mod != 3; }
    bool RipRelative() const { return Memory() && base == kRip; }
    Va RipTarget() const { return next + static_cast<Va>(static_cast<std::intptr_t>(disp)); }
    // The bytes the instruction moves, for mov-like opcodes: 1, 2, 4 or 8.
    int Width() const;
};

// Throws when the bytes at `at` do not decode.
Insn Decode(const Image& image, Va at);

}  // namespace uht::source::x64

#endif
