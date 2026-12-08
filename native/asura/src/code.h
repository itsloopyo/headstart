// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "image.h"

// One instruction of the game's own architecture as discovery reads it, the
// same shape in the 32-bit and the 64-bit build: core's DecodeX86 or DecodeX64
// with the register numbers of the encoding (0 eax/rax, 1 ecx, 2 edx, 3 ebx,
// 4 esp, 5 ebp, 6 esi, 7 edi, 8 to 15 r8 to r15 in the 64-bit build). Core's
// Insn names addresses in 32 bits, so this one carries them as the image's own
// addresses, which are 64-bit in the 64-bit build.
namespace uht::asura {

using source::Image;
using source::Va;

}  // namespace uht::asura

namespace uht::asura::code {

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
    bool prefixF2 = false;
    bool modrm = false;
    std::uint8_t mod = 0;
    int reg = 0;  // ModRM.reg; for 50+r, B8+r and the like, the register in the opcode
    int rm = 0;   // ModRM.rm: the register when mod == 3
    int base = kNone;
    int index = kNone;
    std::int32_t disp = 0;
    bool hasImm = false;  // false for a relative branch, whose operand is `target`
    std::int64_t imm = 0;  // sign-extended from its encoded width
    std::uint64_t immRaw = 0;  // as encoded, zero-extended from its width
    Va target = 0;         // where a relative branch goes; 0 for anything else

    bool Memory() const { return modrm && mod != 3; }
    // The address a memory operand with no register names: RIP-relative in the
    // 64-bit build, an absolute disp32 in the 32-bit one. Nothing for any other.
    std::optional<Va> Absolute() const;
    bool CallRel() const { return opcode == 0xE8; }
    bool JmpRel() const { return opcode == 0xE9; }
    bool Ret() const { return opcode == 0xC3 || opcode == 0xC2; }
};

// Throws when the bytes at `at` are not in the image's code or do not decode.
Insn Decode(const Image& image, Va at);
// Nothing in the same cases, without throwing.
std::optional<Insn> TryDecode(const Image& image, Va at);

}  // namespace uht::asura::code
