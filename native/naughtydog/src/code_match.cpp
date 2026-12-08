// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code_match.h"

#include <cstring>
#include <set>
#include <stdexcept>
#include <string>

namespace uht::nd::found {
namespace {

// How far back ImmediateIn and ImmediateStoredAt look for the immediate.
constexpr std::size_t kImmediateReach = 16;

// The register a one-byte `op r` (mov r32 imm32, pop, xchg with rax) names in its opcode.
int OpcodeRegister(const Insn& i) { return (i.opcode & 7) | (i.rex_b ? 8 : 0); }

bool IsMovImmediate(const Insn& i) { return !i.has_modrm && !i.vex && i.map == 0 && (i.opcode & 0xF8) == 0xB8; }

}  // namespace

bool Sets(const Insn& i, int reg) {
    if (!i.has_modrm) return IsMovImmediate(i) && OpcodeRegister(i) == reg;
    if (i.vex) return false;
    if (IsLea(i, reg) && i.index == Insn::kNone) return true;
    return i.rex_w && i.mod == 3 && ((i.opcode == 0x8B && i.reg == reg) || (i.opcode == 0x89 && i.rm == reg));
}

bool MayWrite(const Insn& i, int reg) {
    if (Sets(i, reg) || IsZeroing(i, reg)) return true;
    if (!i.has_modrm) return !i.vex && i.map == 0 && ((i.opcode & 0xF8) == 0x58 || (i.opcode & 0xF8) == 0x90) && OpcodeRegister(i) == reg;
    if (i.vex) {
        // The VEX instructions that write a general register: by ModRM.reg the conversions to an integer, the mask
        // moves (kmov out of a mask register among them), vpextrw and BMI's andn, bextr, bzhi, pdep, pext, shlx, sarx,
        // shrx, mulx and rorx; by VEX.vvvv blsr, blsmsk, blsi and mulx's high half; by ModRM.rm vmovd/vmovq out of an
        // XMM and the other vpextr forms.
        const std::uint8_t op = i.opcode2;
        const bool byReg = (i.map == 1 && (op == 0x2C || op == 0x2D || op == 0x50 || op == 0x93 || op == 0xC5 || op == 0xD7)) ||
                           (i.map == 2 && op >= 0xF0 && op <= 0xF7 && op != 0xF3) || (i.map == 3 && op == 0xF0);
        const bool byVvvv = i.map == 2 && (op == 0xF3 || op == 0xF6);
        const bool byRm = i.mod == 3 && ((i.map == 1 && op == 0x7E && i.rep == 0) || (i.map == 3 && op >= 0x14 && op <= 0x17));
        return (byReg && i.reg == reg) || (byVvvv && i.vvvv == reg) || (byRm && i.rm == reg);
    }
    const bool readOnly = i.opcode == 0x85 || i.opcode == 0x84 || i.opcode == 0x39 || i.opcode == 0x3B || i.opcode == 0x38 ||
                          i.opcode == 0x3A || (i.opcode == 0x89 && i.mod != 3) || (i.opcode == 0x8B && i.reg != reg);
    return (i.reg == reg || (i.mod == 3 && i.rm == reg)) && !readOnly;
}

std::optional<std::size_t> SetterOf(const std::vector<Insn>& code, std::size_t k, int reg) {
    while (k-- > 0) {
        const Insn& i = code[k];
        if (IsCall(i)) {
            if (IsNonVolatile(reg)) continue;
            return std::nullopt;
        }
        if (Sets(i, reg)) return k;
        if (MayWrite(i, reg)) return std::nullopt;
    }
    return std::nullopt;
}

std::optional<int> MovDestination(const Insn& i) {
    if (i.vex || !i.has_modrm || !i.rex_w || i.mod != 3) return std::nullopt;
    if (i.opcode == 0x8B) return static_cast<int>(i.reg);
    if (i.opcode == 0x89) return static_cast<int>(i.rm);
    return std::nullopt;
}

std::optional<int> CopiedFrom(const Insn& i, int reg) {
    if (i.vex || !i.rex_w || i.mod != 3 || !i.has_modrm) return std::nullopt;
    if (i.opcode == 0x8B && i.reg == reg) return static_cast<int>(i.rm);
    if (i.opcode == 0x89 && i.rm == reg) return static_cast<int>(i.reg);
    return std::nullopt;
}

std::optional<std::uint32_t> RipArg(const std::vector<Insn>& code, std::size_t call, int reg) {
    auto set = SetterOf(code, call, reg);
    if (set) {
        if (const auto from = CopiedFrom(code[*set], reg)) set = SetterOf(code, *set, *from);
    }
    if (!set || !IsLea(code[*set], code[*set].reg) || !code[*set].IsRipRelative()) return std::nullopt;
    return code[*set].RipTarget();
}

std::optional<std::uint32_t> ImmediateIn(const std::vector<Insn>& code, std::size_t k, int reg) {
    for (std::size_t j = k; j-- > 0 && k - j <= kImmediateReach;) {
        const Insn& i = code[j];
        if (IsCall(i)) return std::nullopt;
        if (IsMovImmediate(i) && OpcodeRegister(i) == reg && i.has_imm) return static_cast<std::uint32_t>(i.imm);
        if (MayWrite(i, reg)) return std::nullopt;
    }
    return std::nullopt;
}

std::optional<std::uint32_t> ImmediateStoredAt(const std::vector<Insn>& code, std::size_t k, std::int64_t disp) {
    for (std::size_t j = k; j-- > 0 && k - j <= kImmediateReach;) {
        const Insn& i = code[j];
        if (IsCall(i)) return std::nullopt;
        const bool stores = i.opcode == 0x89 || i.opcode == 0x88 || i.opcode == 0xC7 ||
                            (i.vex && i.map == 1 && (i.opcode2 == 0x11 || i.opcode2 == 0x29 || i.opcode2 == 0x7F));
        if (!i.IsMem(kRsp) || i.disp != disp || !stores) continue;
        if (i.opcode == 0xC7 && i.reg == 0 && i.has_imm && !i.rex_w) return static_cast<std::uint32_t>(i.imm);
        return std::nullopt;
    }
    return std::nullopt;
}

std::uint32_t OnlyFunctionNaming(const Image& image, const char* text) {
    std::set<std::uint32_t> fns;
    for (const std::uint32_t s : image.FindData(text, std::strlen(text) + 1))
        for (const std::uint32_t r : image.RipRefs(s))
            if (const auto fn = image.FunctionOf(r)) fns.insert(*fn);
    if (fns.size() != 1)
        throw std::runtime_error(std::to_string(fns.size()) + " functions name \"" + std::string(text) + "\"; one was expected");
    return *fns.begin();
}

}  // namespace uht::nd::found
