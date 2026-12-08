// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <set>
#include <string>

#include <cameraunlock/memory/x64_analysis.h>

// What discovery asks of single instructions and of the image's cross
// references, shared by the camera, hud and value steps (discovery.h).
namespace uht::four_a {

using cameraunlock::diagnostics::Fail;
using cameraunlock::memory::Insn;
using cameraunlock::memory::pe::Image;
using cameraunlock::memory::x64::Analysis;
using cameraunlock::memory::x64::Insns;

// A call, jmp or ret: where straight-line code ends.
bool LeavesLine(const Insn& in);

// Whether `in`, whose bytes start at `code`, may leave general register `reg`
// holding something else: a register operand it writes, the register in its
// opcode, or one it writes implicitly, for the legacy forms of the one-, two-
// and three-byte maps. A byte form's 4..7 may be ah..bh, so it counts for
// 0..3 too. A call, direct or indirect, may change the Windows x64 volatile
// registers, as insn::Clobbers says. A VEX instruction, whose operands are not
// decoded, counts as writing every register.
bool MayWrite(const std::uint8_t* code, const Insn& in, int reg);

namespace shape {

constexpr int kRbx = 3, kR8 = 8, kR9 = 9;

std::string Hex(std::uint32_t v);

// " 0x1 0x2 ...", for a failure that lists what it found.
template <class Container>
std::string HexList(const Container& rvas) {
    std::string list;
    for (const std::uint32_t v : rvas) list += " " + Hex(v);
    return list;
}

// call [reg + disp] or call reg (FF /2).
inline bool IsIndirectCall(const Insn& in) { return in.opcode == 0xFF && in.has_modrm && in.reg == 2; }
// A direct rel32 call or an indirect one.
inline bool IsAnyCall(const Insn& in) { return cameraunlock::memory::x64::insn::IsCall(in) || IsIndirectCall(in); }
// call [base + disp]: a virtual call through the vtable in `base`.
inline bool IsCallThrough(const Insn& in, int base) { return IsIndirectCall(in) && in.IsMem(base); }

// add reg, imm (either width of immediate), 64-bit.
inline bool IsAddImm(const Insn& in, int reg) {
    return (in.opcode == 0x81 || in.opcode == 0x83) && in.rex_w && in.has_modrm && in.mod == 3 && (in.reg & 7) == 0 && in.rm == reg &&
           in.has_imm;
}

// movss or movups xmm, [mem] (0F 10 with no prefix or F3), and the stores (0F 11).
inline bool IsXmmLoad(const Insn& in) { return !in.vex && in.map == 1 && in.opcode2 == 0x10 && in.HasMemory() && (in.rep == 0 || in.rep == 0xF3); }
inline bool IsXmmStore(const Insn& in) { return !in.vex && in.map == 1 && in.opcode2 == 0x11 && in.HasMemory() && (in.rep == 0 || in.rep == 0xF3); }
// movsd xmm, [mem] (F2 0F 10) and its store (F2 0F 11).
inline bool IsMovsdLoad(const Insn& in) { return !in.vex && in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF2 && in.HasMemory(); }
inline bool IsMovsdStore(const Insn& in) { return !in.vex && in.map == 1 && in.opcode2 == 0x11 && in.rep == 0xF2 && in.HasMemory(); }
// mov r32/r64, [mem] and mov [mem], r32/r64.
inline bool IsGprLoad(const Insn& in) { return in.opcode == 0x8B && in.HasMemory() && !in.opsize16; }
inline bool IsGprStore(const Insn& in) { return in.opcode == 0x89 && in.HasMemory() && !in.opsize16; }

// An SSE instruction with prefix `rep` (0 for none) and 0F opcode `op2` whose
// memory operand is a register plus a displacement.
inline bool IsSseOffBase(const Insn& in, std::uint8_t rep, std::uint8_t op2) {
    return !in.vex && in.map == 1 && in.opcode2 == op2 && in.rep == rep && !in.opsize16 && in.HasMemory() && in.base != Insn::kRip &&
           in.base != Insn::kNone && in.index == Insn::kNone;
}

// Whether a byte form's register `r` is ah..bh: 4..7 with no REX prefix.
bool HighByte(const std::uint8_t* code, const Insn& in, int r);

// Whether `in` may leave xmm`reg` holding something else. Any 0F, 0F 38 or 0F
// 3A map instruction whose ModRM.reg is `reg` counts, apart from the compares
// and the stores, which read it; a store between registers writes its rm. A
// general register written through the same field (movzx eax) counts too,
// which only ever refuses a match.
bool MayWriteXmm(const Insn& in, int reg);

// Walks a function's instructions forward, one match at a time.
class Walk {
public:
    explicit Walk(const Insns& fn) : fn_(fn) {}
    template <class Pred>
    const Insn* Next(Pred pred) {
        for (; i_ < fn_.size(); ++i_)
            if (pred(fn_[i_])) return &fn_[i_++];
        return nullptr;
    }

private:
    const Insns& fn_;
    std::size_t i_ = 0;
};

// The functions with a RIP-relative operand on `rva`.
std::set<std::uint32_t> FunctionsReading(const Analysis& an, std::uint32_t rva);

// Where the string `text`, with its terminator, sits in .rdata, when it is there exactly once.
bool StringOnce(const Image& img, const char* text, std::uint32_t& at, Fail& fail);

// The one function that references the string `text` (with its terminator) in .rdata.
bool FunctionReferencing(const Image& img, const Analysis& an, const char* text, std::uint32_t& fn, std::uint32_t& stringRva, Fail& fail);

// What rcx holds at `site`: a static (its RVA in `staticRva`), the function's
// own first argument, or something else.
enum class RcxAt { Static, Own, Other };
RcxAt RcxAtSite(const Analysis& an, std::uint32_t site, std::uint32_t& staticRva);

}  // namespace shape
}  // namespace uht::four_a
