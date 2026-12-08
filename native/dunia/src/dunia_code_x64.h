// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "dunia_code.h"
#include "hde/hde64.h"

// The 64-bit builds' code as the discoveries read it, decoded with hde64.
namespace uht::dunia::code {

struct Instruction {
    std::uintptr_t at = 0;
    hde64s hs{};
};

// The instructions from `start` that begin within `length` bytes, up to the
// first that does not read or decode.
inline std::vector<Instruction> Decode(const cameraunlock::memory::Memory& mem, std::uintptr_t start, std::size_t length) {
    std::vector<Instruction> out;
    for (std::uintptr_t at = start; at < start + length;) {
        std::array<std::uint8_t, 16> bytes{};
        Instruction i;
        i.at = at;
        if (!mem.Read(at, bytes.data(), bytes.size())) break;
        if (hde64_disasm(bytes.data(), &i.hs) == 0 || (i.hs.flags & F_ERROR)) break;
        at += i.hs.len;
        out.push_back(i);
    }
    return out;
}

// The ModRM reg and r/m fields with their REX bits: rax = 0 .. r15 = 15.
inline unsigned Reg(const hde64s& hs) { return hs.modrm_reg | (hs.rex_r << 3); }
inline unsigned Rm(const hde64s& hs) { return hs.modrm_rm | (hs.rex_b << 3); }

inline bool RipRelative(const hde64s& hs) { return (hs.flags & F_MODRM) && hs.modrm_mod == 0 && hs.modrm_rm == 5; }
inline std::uintptr_t RipTarget(const Instruction& i) { return i.at + i.hs.len + static_cast<std::int32_t>(i.hs.disp.disp32); }

// A call rel32 and where it goes.
inline bool Call(const Instruction& i) { return i.hs.opcode == 0xE8; }
inline std::uintptr_t CallTarget(const Instruction& i) { return i.at + 5 + static_cast<std::int32_t>(i.hs.imm.imm32); }

// `mov to, from` between 64-bit registers, either encoding.
inline bool MovReg(const hde64s& hs, unsigned to, unsigned from) {
    if (!hs.rex_w || !(hs.flags & F_MODRM) || hs.modrm_mod != 3) return false;
    if (hs.opcode == 0x8B) return Reg(hs) == to && Rm(hs) == from;
    if (hs.opcode == 0x89) return Rm(hs) == to && Reg(hs) == from;
    return false;
}

}  // namespace uht::dunia::code
