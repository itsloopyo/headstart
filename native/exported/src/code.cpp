// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code.h"
#include "exports.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>

#if defined(_WIN64)
#include "hde/hde64.h"
#else
#include "hde/hde32.h"
#endif

namespace uht::exported::code {
namespace {

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRbx = 3, kRsp = 4, kRbp = 5, kRsi = 6, kRdi = 7, kR11 = 11;

std::string Hex(std::uint64_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

// ModRM, SIB and displacement from `b[q]` on, with the REX or VEX high bits.
void ReadModrm(const std::uint8_t* b, std::size_t& q, int r, int x, int bb, Insn& in) {
    const std::uint8_t modrm = b[q++];
    in.modrm = true;
    in.mod = modrm >> 6;
    in.reg = ((modrm >> 3) & 7) | (r << 3);
    const int rm = modrm & 7;
    in.rm = rm | (bb << 3);
    if (in.mod == 3) return;
    bool disp32 = in.mod == 2;
    if (rm == 4) {
        const std::uint8_t sib = b[q++];
        in.base = (sib & 7) | (bb << 3);
        const int index = ((sib >> 3) & 7) | (x << 3);
        in.index = index == 4 ? -1 : index;
        in.scale = 1 << (sib >> 6);
        if (in.mod == 0 && (sib & 7) == 5) {
            in.base = -1;
            disp32 = true;
        }
    } else if (in.mod == 0 && rm == 5) {
        in.ripRelative = true;
        disp32 = true;
    } else {
        in.base = in.rm;
    }
    if (in.mod == 1) {
        in.disp = static_cast<std::int8_t>(b[q]);
        q += 1;
    } else if (disp32) {
        std::int32_t d;
        std::memcpy(&d, b + q, 4);
        in.disp = d;
        q += 4;
    }
}

Insn DecodeVex(const std::uint8_t* b, std::size_t p) {
    Insn in;
    in.vex = true;
    std::size_t q = p + 1;
    int r = ((b[q] >> 7) & 1) ^ 1, x = 0, bb = 0;
    std::uint8_t last;  // the byte with vvvv, L and pp
    if (b[p] == 0xC4) {
        x = ((b[q] >> 6) & 1) ^ 1;
        bb = ((b[q] >> 5) & 1) ^ 1;
        in.map = b[q] & 0x1F;
        in.rexW = (b[q + 1] >> 7) != 0;
        last = b[q + 1];
        q += 2;
    } else {
        in.map = 1;
        last = b[q];
        q += 1;
    }
    in.vvvv = (~last >> 3) & 0xF;
    in.vexL = ((last >> 2) & 1) != 0;
    in.pp = last & 3;
    in.opcode = b[q++];
    // vzeroupper and vzeroall are the only VEX instructions without a ModRM.
    if (!(in.map == 1 && in.opcode == 0x77)) ReadModrm(b, q, r, x, bb, in);
    const bool imm8 = in.map == 3 || (in.map == 1 && ((in.opcode >= 0x70 && in.opcode <= 0x73) || in.opcode == 0xC2 ||
                                                      in.opcode == 0xC4 || in.opcode == 0xC5 || in.opcode == 0xC6));
    if (imm8) {
        in.hasImm = true;
        in.imm = b[q];
    }
    in.len = q + (imm8 ? 1 : 0);
    if (in.map < 1 || in.map > 3) in.error = true;
    return in;
}

// What a decoded instruction does to the flow: a call, a jump, a return, and
// where a relative one goes. `imm8` and `imm32` are its immediate.
void Branches(Insn& in, std::uintptr_t next, std::uint8_t imm8, std::uint32_t imm32) {
    if (in.map == 0) {
        switch (in.opcode) {
            case 0xE8:
                in.call = true;
                in.branchTarget = next + static_cast<std::int32_t>(imm32);
                break;
            case 0xE9:
                in.jump = true;
                in.branchTarget = next + static_cast<std::int32_t>(imm32);
                break;
            case 0xEB:
                in.jump = true;
                in.branchTarget = next + static_cast<std::int8_t>(imm8);
                break;
            case 0xC2:
            case 0xC3:
            case 0xCC:
                in.ret = true;
                break;
            case 0xFF:
                if (in.modrm && (in.reg & 7) == 2) in.call = true;
                if (in.modrm && (in.reg & 7) == 4) in.jump = true;
                break;
            default:
                // jcc rel8, and loop/loope/loopne/jecxz.
                if ((in.opcode >= 0x70 && in.opcode <= 0x7F) || (in.opcode >= 0xE0 && in.opcode <= 0xE3)) {
                    in.jump = in.conditional = true;
                    in.branchTarget = next + static_cast<std::int8_t>(imm8);
                }
        }
    } else if (in.opcode >= 0x80 && in.opcode <= 0x8F) {
        in.jump = in.conditional = true;
        in.branchTarget = next + static_cast<std::int32_t>(imm32);
    }
}

#if defined(_WIN64)

Insn DecodeLegacy(const std::uint8_t* b, std::uintptr_t at) {
    hde64s hs{};
    Insn in;
    in.len = hde64_disasm(b, &hs);
    if ((hs.flags & F_ERROR) || in.len == 0) {
        in.error = true;
        return in;
    }
    in.rexW = hs.rex_w != 0;
    in.word = in.rexW;
    in.map = hs.opcode == 0x0F ? 1 : 0;
    in.opcode = in.map == 1 ? hs.opcode2 : hs.opcode;
    in.pp = hs.p_rep == 0xF3 ? 2 : hs.p_rep == 0xF2 ? 3 : hs.p_66 ? 1 : 0;
    if ((in.map == 0 && ((in.opcode >= 0x50 && in.opcode <= 0x5F) || (in.opcode >= 0x90 && in.opcode <= 0x97) ||
                         (in.opcode >= 0xB0 && in.opcode <= 0xBF))) ||
        (in.map == 1 && in.opcode >= 0xC8 && in.opcode <= 0xCF))
        in.opreg = (in.opcode & 7) | (hs.rex_b << 3);
    if (hs.flags & F_MODRM) {
        in.modrm = true;
        in.mod = hs.modrm_mod;
        in.reg = hs.modrm_reg | (hs.rex_r << 3);
        in.rm = hs.modrm_rm | (hs.rex_b << 3);
        if (in.mod != 3) {
            if (hs.flags & F_SIB) {
                in.base = (hs.modrm_mod == 0 && hs.sib_base == 5) ? -1 : (hs.sib_base | (hs.rex_b << 3));
                const int index = hs.sib_index | (hs.rex_x << 3);
                in.index = index == 4 ? -1 : index;
                in.scale = 1 << hs.sib_scale;
            } else if (in.mod == 0 && hs.modrm_rm == 5) {
                in.ripRelative = true;
            } else {
                in.base = in.rm;
            }
            if (hs.flags & F_DISP8) in.disp = static_cast<std::int8_t>(hs.disp.disp8);
            else if (hs.flags & F_DISP32) in.disp = static_cast<std::int32_t>(hs.disp.disp32);
        }
    }
    if (hs.flags & F_IMM8) in.imm = hs.imm.imm8;
    else if (hs.flags & F_IMM16) in.imm = hs.imm.imm16;
    else if (hs.flags & F_IMM32) in.imm = hs.imm.imm32;
    else if (hs.flags & F_IMM64) in.imm = hs.imm.imm64;
    in.hasImm = (hs.flags & (F_IMM8 | F_IMM16 | F_IMM32 | F_IMM64)) != 0;
    Branches(in, at + in.len, hs.imm.imm8, hs.imm.imm32);
    return in;
}

#else

Insn DecodeLegacy(const std::uint8_t* b, std::uintptr_t at) {
    hde32s hs{};
    Insn in;
    in.len = hde32_disasm(b, &hs);
    if ((hs.flags & F_ERROR) || in.len == 0) {
        in.error = true;
        return in;
    }
    in.word = !hs.p_66;
    in.map = hs.opcode == 0x0F ? 1 : 0;
    in.opcode = in.map == 1 ? hs.opcode2 : hs.opcode;
    in.pp = hs.p_rep == 0xF3 ? 2 : hs.p_rep == 0xF2 ? 3 : hs.p_66 ? 1 : 0;
    if ((in.map == 0 && ((in.opcode >= 0x50 && in.opcode <= 0x5F) || (in.opcode >= 0x90 && in.opcode <= 0x97) ||
                         (in.opcode >= 0xB0 && in.opcode <= 0xBF))) ||
        (in.map == 1 && in.opcode >= 0xC8 && in.opcode <= 0xCF))
        in.opreg = in.opcode & 7;
    // fs: and gs: name thread data (the TEB, TLS), never a global.
    const bool threadData = hs.p_seg == 0x64 || hs.p_seg == 0x65;
    // 16-bit addressing (a 67 prefix) is not decoded: none of the readers can
    // place such an operand.
    if ((hs.flags & F_MODRM) && hs.p_67) in.error = true;
    if (hs.flags & F_MODRM) {
        in.modrm = true;
        in.mod = hs.modrm_mod;
        in.reg = hs.modrm_reg;
        in.rm = hs.modrm_rm;
        if (in.mod != 3) {
            if (hs.flags & F_SIB) {
                in.base = (hs.modrm_mod == 0 && hs.sib_base == 5) ? -1 : hs.sib_base;
                in.index = hs.sib_index == 4 ? -1 : hs.sib_index;
                in.scale = 1 << hs.sib_scale;
                in.ripRelative = in.base == -1 && in.index == -1 && !threadData;  // [disp32] through a SIB
            } else if (in.mod == 0 && hs.modrm_rm == 5) {
                in.ripRelative = !threadData;  // [disp32]: an absolute address
            } else {
                in.base = in.rm;
            }
            if (hs.flags & F_DISP8) in.disp = static_cast<std::int8_t>(hs.disp.disp8);
            else if (hs.flags & F_DISP32) in.disp = static_cast<std::int32_t>(hs.disp.disp32);
        }
    }
    if (hs.flags & F_IMM8) in.imm = hs.imm.imm8;
    else if (hs.flags & F_IMM16) in.imm = hs.imm.imm16;
    else if (hs.flags & F_IMM32) in.imm = hs.imm.imm32;
    in.hasImm = (hs.flags & (F_IMM8 | F_IMM16 | F_IMM32)) != 0;
    // mov al/eax, [moffs32] and mov [moffs32], al/eax name a global by its
    // address. They read as the ModRM forms they equal (8A, 8B, 88, 89 with
    // al or eax and [disp32]), so the readers see one shape for both.
    if (in.map == 0 && in.opcode >= 0xA0 && in.opcode <= 0xA3 && !hs.p_67 && !threadData) {
        static constexpr std::uint8_t kSame[4] = {0x8A, 0x8B, 0x88, 0x89};
        in.opcode = kSame[in.opcode - 0xA0];
        in.modrm = true;
        in.mod = 0;
        in.reg = kRax;
        in.rm = 5;
        in.disp = static_cast<std::int32_t>(hs.imm.imm32);
        in.ripRelative = true;
        in.ripTarget = hs.imm.imm32;
        in.hasImm = false;
        in.imm = 0;
    }
    Branches(in, at + in.len, hs.imm.imm8, hs.imm.imm32);
    return in;
}

#endif

bool Prefix(std::uint8_t b) {
    return b == 0x66 || b == 0x67 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x3E || b == 0x26 || b == 0x36 ||
           b == 0x64 || b == 0x65 || b == 0xF0;
}

// Calls `each` with every instruction of the function part [begin, end) until
// it returns false or the decode fails; returns where it stopped.
template <class F>
std::uintptr_t Walk(const cameraunlock::memory::Memory& mem, std::uintptr_t begin, std::uintptr_t end, F&& each) {
    std::uintptr_t at = begin;
    while (at < end) {
        const Insn in = Decode(mem, at);
        if (in.error) return at;
        if (!each(at, in)) return at;
        at += in.len;
    }
    return at;
}

// SSE, AVX and MMX forms in the 0F map whose register operands are all vector
// registers, so they write no general-purpose register.
bool VectorOnly(std::uint8_t o) {
    return (o >= 0x10 && o <= 0x17) || (o >= 0x28 && o <= 0x2B) || o == 0x2E || o == 0x2F || (o >= 0x51 && o <= 0x7D) ||
           o == 0x7F || o == 0xC2 || o == 0xC3 || o == 0xC4 || o == 0xC6 || (o >= 0xD0 && o <= 0xD6) || (o >= 0xD8 && o <= 0xFE);
}

// Whether `in` may write the memory its operand names. Errs on yes.
bool MayStore(const Insn& in) {
    if (!in.Memory()) return false;
    const std::uint8_t o = in.opcode;
    const int ext = in.reg & 7;
    if (in.map == 0) {
        switch (o) {
            case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
            case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x38: case 0x39:
            case 0x3A: case 0x3B: case 0x63: case 0x69: case 0x6B: case 0x84: case 0x85: case 0x8A:
            case 0x8B: case 0x8D:
                return false;
            case 0x80: case 0x81: case 0x83: return ext != 7;
            case 0xF6: case 0xF7: return ext == 2 || ext == 3;
            case 0xFF: return ext <= 1;
            default: return true;
        }
    }
    if (in.map == 1) {
        if (!in.vex && (o == 0x38 || o == 0x3A)) return true;
        switch (o) {
            case 0x00: case 0x01: case 0x11: case 0x13: case 0x17: case 0x29: case 0x2B: case 0x7F: case 0xAB:
            case 0xA4: case 0xA5: case 0xAC: case 0xAD: case 0xAE: case 0xB0: case 0xB1: case 0xB3: case 0xBB:
            case 0xC0: case 0xC1: case 0xC3: case 0xC7: case 0xD6: case 0xE7:
                return true;
            case 0x7E: return in.pp != 2;
            case 0xBA: return ext >= 5;
            default: return o >= 0x90 && o <= 0x9F;
        }
    }
    if (in.map == 2) return o == 0x2E || o == 0x2F || o == 0x8E || o == 0xF1;
    return (o >= 0x14 && o <= 0x17) || o == 0x19 || o == 0x1D || o == 0x39;
}

// How many bytes a store `MayStore` allows may write, rounded up.
std::size_t StoreSize(const Insn& in) {
    // x87 stores up to fnsave's 108 bytes; fxsave and xsave write a state area.
    if (in.map == 0 && in.opcode >= 0xD8 && in.opcode <= 0xDF) return 108;
    if (in.map == 1 && in.opcode == 0xAE) return 4096;
    if (in.map >= 1 && !(in.map == 1 && in.opcode >= 0x90 && in.opcode <= 0x9F)) return in.vexL ? 32 : 16;
    if (in.map == 1) return 1;
    return in.rexW ? 8 : 4;
}

// A function's instructions, part by part in address order.
struct Listing {
    std::vector<std::uintptr_t> at;
    std::vector<Insn> insn;
    std::set<std::uintptr_t> labels;  // where its jumps land, and the parts not reached by falling through
    bool tableJump = false;           // it jumps through a register or a table, to places not known
};

Listing Read(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function) {
    const std::vector<cameraunlock::memory::Range> parts = codeMap.Parts(function);
    if (parts.empty())
        throw std::runtime_error("the function at " + Hex(function) +
                                 (kPointerSize == 8 ? " has no unwind entry" : ": the code reachable from it does not all decode"));
    Listing out;
    std::uintptr_t next = 0;
    for (const cameraunlock::memory::Range& part : parts) {
        if (part.begin != next && !out.at.empty()) out.labels.insert(part.begin);
        const std::uintptr_t stopped = Walk(mem, part.begin, part.end, [&](std::uintptr_t a, const Insn& in) {
            out.at.push_back(a);
            out.insn.push_back(in);
            if (in.jump && in.branchTarget) out.labels.insert(in.branchTarget);
            // A tail call through a vtable or an import is `jmp [reg + d]` or `jmp [rip + d]`.
            if (in.jump && !in.branchTarget && !(in.Memory() && (in.ripRelative || (in.base >= 0 && in.index < 0))))
                out.tableJump = true;
            return true;
        });
        if (stopped < part.end) throw std::runtime_error("the code at " + Hex(stopped) + " does not decode");
        next = stopped;
    }
    return out;
}

// Whether `in`, at `at`, names `target` by its address: a RIP-relative
// operand on x64; on x86 an absolute one, or an immediate (push offset, mov r,
// offset), whose four bytes a relocation covers, as a pointer's are.
bool Names(const cameraunlock::memory::Memory& mem, const PointerWords& words, std::uintptr_t at, const Insn& in, std::uintptr_t target) {
    if constexpr (kPointerSize == 8) {
        (void)mem;
        (void)words;
        (void)at;
        return in.ripRelative && in.ripTarget == target;
    } else {
        if (!(in.ripRelative && in.ripTarget == target) && !(in.hasImm && !in.call && !in.jump && !in.conditional && in.imm == target))
            return false;
        for (std::size_t k = 0; k + 4 <= in.len; ++k)
            if (mem.Or0<std::uint32_t>(at + k) == target && words.At(at + k)) return true;
        return false;
    }
}

void RefuseTableJumps(const Listing& l, std::uintptr_t function) {
    if (l.tableJump)
        throw std::runtime_error("the function at " + Hex(function) + " jumps through a table, so where its code is entered is not known");
}

bool NonVolatile(int r) { return r == kRbx || r == kRbp || r == kRsi || r == kRdi || (r >= 12 && r <= 15); }

// `mov r, rcx` into a register a call keeps: the register, or -1.
int CopyOfRcx(const Insn& in) {
    if (in.vex || in.map != 0 || !in.word || !in.modrm || in.mod != 3) return -1;
    int r = -1;
    if (in.opcode == 0x8B && in.rm == kRcx) r = in.reg;
    if (in.opcode == 0x89 && in.reg == kRcx) r = in.rm;
    return NonVolatile(r) ? r : -1;
}

// Instruction `i` gives register `r` back its caller's value on the way out:
// `pop r`, or `mov r, [rsp + d]` (or [r11 + d], where MSVC keeps rsp in an
// epilogue), followed by a ret or a jump out of the function with no label,
// call or conditional jump between.
bool Restores(const Listing& l, std::size_t i, int r) {
    const Insn& in = l.insn[i];
    if (in.vex || in.map != 0) return false;
    const bool pop = in.opcode >= 0x58 && in.opcode <= 0x5F && in.opreg == r;
    const bool load = in.opcode == 0x8B && in.word && in.Memory() && !in.ripRelative && (in.base == kRsp || in.base == kR11) &&
                      in.index < 0 && in.reg == r;
    if (!pop && !load) return false;
    for (std::size_t j = i + 1; j < l.insn.size(); ++j) {
        const Insn& next = l.insn[j];
        if (l.labels.count(l.at[j]) || next.call || next.conditional) return false;
        if (next.ret) return true;
        if (next.jump) return !next.branchTarget || std::find(l.at.begin(), l.at.end(), next.branchTarget) == l.at.end();
    }
    return false;
}

// For each instruction, the registers holding `this` when it runs, as bits.
std::vector<std::uint32_t> ThisMasks(const Listing& l) {
    const std::size_t n = l.insn.size();
    std::vector<std::uint32_t> mask(n, 0);
    int defined[16];
    std::fill(std::begin(defined), std::end(defined), -1);
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0 && l.labels.count(l.at[i])) break;
        mask[i] |= 1u << kRcx;
        const Insn& in = l.insn[i];
        const int r = CopyOfRcx(in);
        if (r >= 0 && defined[r] < 0) defined[r] = static_cast<int>(i);
        if (in.call || in.jump || in.ret || MayWrite(in, kRcx)) break;
    }
    for (int r = 0; r < 16; ++r) {
        if (defined[r] < 0) continue;
        bool kept = true;
        for (std::size_t j = 0; j < n && kept; ++j)
            if (static_cast<int>(j) != defined[r] && MayWrite(l.insn[j], r) && !Restores(l, j, r)) kept = false;
        if (!kept) continue;
        bool holds = false;
        for (std::size_t i = 0; i < n; ++i) {
            if (static_cast<int>(i) > defined[r] && l.labels.count(l.at[i])) holds = true;
            if (holds) mask[i] |= 1u << r;
            if (static_cast<int>(i) == defined[r]) holds = true;
            else if (Restores(l, i, r)) holds = false;
        }
    }
    return mask;
}

// An SSE or AVX instruction that reads a float from memory: a move into a
// vector register, a compare, a conversion to double, or arithmetic.
bool LoadsFloat(const Insn& in) {
    if (in.map != 1 || !in.Memory()) return false;
    const std::uint8_t o = in.opcode;
    return o == 0x10 || o == 0x28 || o == 0x2E || o == 0x2F || o == 0x51 || o == 0x58 || o == 0x59 || o == 0x5A ||
           (o >= 0x5C && o <= 0x5F);
}

// The member `in` reads or writes at `this + offset`, through a register in `mask`.
bool ThisOperand(const Insn& in, std::uint32_t mask) {
    return in.Memory() && !in.ripRelative && in.index < 0 && in.base >= 0 && ((mask >> in.base) & 1);
}

std::vector<char> ReadRange(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::Range& r) {
    std::vector<char> bytes(r.end - r.begin);
    if (!mem.Read(r.begin, bytes.data(), bytes.size())) throw std::runtime_error("the section at " + Hex(r.begin) + " does not read");
    return bytes;
}

// Every place `bytes` is stored in `ranges`.
std::vector<std::uintptr_t> Find(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, const std::string& bytes) {
    std::vector<std::uintptr_t> out;
    const std::boyer_moore_horspool_searcher search(bytes.begin(), bytes.end());
    for (const cameraunlock::memory::Range& r : ranges) {
        const std::vector<char> data = ReadRange(mem, r);
        for (auto it = data.begin();;) {
            it = std::search(it, data.end(), search);
            if (it == data.end()) break;
            out.push_back(r.begin + static_cast<std::uintptr_t>(it - data.begin()));
            ++it;
        }
    }
    return out;
}

// "A::B" as MSVC's type descriptor names it: ".?AVB@A@@", or ".?AUB@A@@" for a struct.
std::string TypeName(const std::string& klass, char kind) {
    std::vector<std::string> parts;
    for (std::size_t at = 0;;) {
        const std::size_t sep = klass.find("::", at);
        parts.push_back(klass.substr(at, sep == std::string::npos ? std::string::npos : sep - at));
        if (sep == std::string::npos) break;
        at = sep + 2;
    }
    std::string out = ".?A";
    out += kind;
    for (std::size_t i = parts.size(); i-- > 0;) out += parts[i] + "@";
    return out + "@";
}

// MSVC's RTTI records refer to each other by RVA on x64 and by address on
// x86, where a type descriptor's name also starts 8 bytes in rather than 16
// and a complete object locator has signature 0 and no RVA of its own.
constexpr std::size_t kTypeName = 2 * kPointerSize;
constexpr std::uint32_t kLocatorSignature = kPointerSize == 8 ? 1 : 0;

// A reference in an RTTI record of the module at `base`, as an RVA.
std::uint32_t RttiRva(const cameraunlock::memory::Memory& mem, std::uintptr_t base, std::uint32_t field) {
    if constexpr (kPointerSize == 8) {
        (void)mem;
        (void)base;
        return field;
    } else {
        return static_cast<std::uint32_t>(field - HeaderBase(mem, base));
    }
}

// The RTTI locators of class `klass`'s complete objects, one for each vtable
// they hold, as the vtable's offset in the object and the locator's RVA.
std::vector<std::pair<std::uint32_t, std::uint32_t>> Locators(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass) {
    std::vector<cameraunlock::memory::Range> data = map.writable;
    data.insert(data.end(), map.readonly.begin(), map.readonly.end());
    std::vector<std::uint32_t> types;
    for (const char kind : {'V', 'U'})
        for (const std::uintptr_t at : Find(mem, data, TypeName(klass, kind) + std::string(1, '\0')))
            if ((at - kTypeName - map.base) % kPointerSize == 0) types.push_back(static_cast<std::uint32_t>(at - kTypeName - map.base));
    if (types.size() != 1)
        throw std::runtime_error("RTTI names class " + klass + " " + std::to_string(types.size()) + " times; this needs once");
    const auto headerBase = static_cast<std::uint32_t>(HeaderBase(mem, map.base));
    const std::uint32_t typeRef = kPointerSize == 8 ? types.front() : headerBase + types.front();
    std::vector<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const cameraunlock::memory::Range& r : map.readonly) {
        const std::vector<char> bytes = ReadRange(mem, r);
        // An x64 locator is six dwords, an x86 one five.
        constexpr std::size_t kLocatorBytes = kPointerSize == 8 ? 24 : 20;
        for (std::size_t i = (4 - (r.begin - map.base) % 4) % 4; i + kLocatorBytes <= bytes.size(); i += 4) {
            std::uint32_t v[6] = {};
            std::memcpy(v, bytes.data() + i, kLocatorBytes);
            const auto rva = static_cast<std::uint32_t>(r.begin + i - map.base);
            if (v[0] != kLocatorSignature || v[3] != typeRef) continue;
            if constexpr (kPointerSize == 8) {
                if (v[5] != rva) continue;
            } else {
                // No RVA of its own to check: its class descriptor must lie in
                // the module, and its type reference be a pointer the module
                // was linked with.
                if (v[4] - headerBase >= map.end - map.base || !PointerWords(mem, map).At(r.begin + i + 12)) continue;
            }
            found.push_back({v[1], rva});
        }
    }
    return found;
}

// The RVA of the complete object locator RTTI gives class `klass` at `at`.
std::uint32_t Locator(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass, std::int64_t at = 0) {
    std::vector<std::uint32_t> found;
    for (const auto& [offset, rva] : Locators(mem, map, klass))
        if (static_cast<std::int64_t>(offset) == at) found.push_back(rva);
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " RTTI locators place class " + klass + " at offset " +
                                 Hex(static_cast<std::uint64_t>(at)) + "; this needs one");
    return found.front();
}

}  // namespace

Insn Decode(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    std::uint8_t b[32] = {};
    std::size_t got = 15;
    while (got && !mem.Read(at, b, got)) --got;
    if (!got) {
        Insn in;
        in.error = true;
        return in;
    }
    std::size_t p = 0;
    while (p < got && Prefix(b[p])) ++p;
    // Outside 64-bit mode C4 and C5 are LES and LDS unless the next byte's
    // top bits are set, which a ModRM of theirs cannot have.
    const bool vex = p < got && (b[p] == 0xC4 || b[p] == 0xC5) && (kPointerSize == 8 || (p + 1 < got && (b[p + 1] & 0xC0) == 0xC0));
    Insn in = vex ? DecodeVex(b, p) : DecodeLegacy(b, at);
    if (in.len > got) in.error = true;
    if (in.ripRelative && !in.ripTarget)
        in.ripTarget = kPointerSize == 8 ? static_cast<std::uintptr_t>(at + in.len + in.disp) : static_cast<std::uint32_t>(in.disp);
    return in;
}

ModuleCode::ModuleCode(std::uintptr_t base) : module_(base) {}

#if defined(_WIN64)

cameraunlock::memory::Range ModuleCode::PartAt(std::uintptr_t at) const { return module_.PartAt(at); }
std::uintptr_t ModuleCode::RootOf(std::uintptr_t at) const { return module_.RootOf(at); }
std::vector<cameraunlock::memory::Range> ModuleCode::Parts(std::uintptr_t root) const { return module_.Parts(root); }

#else

namespace {

// More than the largest function these readers take apart; a walk that
// reaches it has left its function.
constexpr std::size_t kMostInstructions = 100000;
// How far back from an address RootOf looks for the entry of its function.
constexpr std::size_t kMostEntriesBack = 64;
constexpr std::uintptr_t kMostBytesBack = 0x100000;

// Whether the code before `at` ends a function, so one may start at `at`:
// int3 or nop padding, or a return or an unconditional jump with at most one
// padding byte after it. One CC or 90 alone is also the last byte of many
// instructions ([ebp-34h] is 45 CC), so it does not count by itself.
bool EndsBefore(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t at) {
    for (const cameraunlock::memory::Range& r : map.code)
        if (r.begin == at) return true;
    constexpr std::size_t kBack = 16;
    std::uint8_t b[kBack] = {};
    if (!mem.Read(at - kBack, b, kBack)) return false;
    std::size_t end = kBack;
    while (end && (b[end - 1] == 0xCC || b[end - 1] == 0x90)) --end;
    if (kBack - end >= 2) return true;
    return (end >= 1 && b[end - 1] == 0xC3) || (end >= 3 && b[end - 3] == 0xC2) || (end >= 5 && b[end - 5] == 0xE9) ||
           (end >= 2 && b[end - 2] == 0xEB);
}

bool InRuns(const std::vector<cameraunlock::memory::Range>& runs, std::uintptr_t at) {
    const auto it = std::upper_bound(runs.begin(), runs.end(), at, [](std::uintptr_t a, const cameraunlock::memory::Range& r) { return a < r.begin; });
    return it != runs.begin() && at < std::prev(it)->end;
}

}  // namespace

ModuleCode::Reached ModuleCode::Walk(const cameraunlock::memory::ModuleMap& map, std::uintptr_t entry, const std::vector<std::uintptr_t>& strong,
                                     std::vector<std::uintptr_t>* calls) {
    const cameraunlock::memory::ProcessMemory mem;
    const auto isStrong = [&](std::uintptr_t at) { return std::binary_search(strong.begin(), strong.end(), at); };
    const auto tailCall = [&](std::uintptr_t to) { return to <= entry || !map.InCode(to) || isStrong(to); };
    std::vector<std::pair<std::uintptr_t, std::size_t>> insns;
    std::vector<std::uintptr_t> called;
    std::set<std::uintptr_t> seen;
    std::vector<std::uintptr_t> work{entry};
    bool whole = true;
    while (whole && !work.empty()) {
        std::uintptr_t at = work.back();
        work.pop_back();
        while (seen.insert(at).second) {
            if (seen.size() > kMostInstructions || !map.InCode(at)) {
                whole = false;
                break;
            }
            // Run on into another function's start: this one ended in a call
            // that does not return.
            if (at != entry && isStrong(at)) break;
            const Insn in = Decode(mem, at);
            if (in.error) {
                whole = false;
                break;
            }
            insns.push_back({at, in.len});
            if (in.call && in.branchTarget) called.push_back(in.branchTarget);
            if (in.ret) break;
            if (in.jump && !in.conditional) {
                // Through a register or a table, or on to another function.
                if (!in.branchTarget || tailCall(in.branchTarget)) break;
                at = in.branchTarget;
                continue;
            }
            if (in.conditional && !tailCall(in.branchTarget)) work.push_back(in.branchTarget);
            at += in.len;
        }
    }
    Reached reached;
    reached.whole = whole;
    std::sort(insns.begin(), insns.end());
    for (const auto& [at, len] : insns) {
        if (!reached.runs.empty() && at <= reached.runs.back().end)
            reached.runs.back().end = std::max(reached.runs.back().end, at + len);
        else
            reached.runs.push_back({at, at + len});
    }
    if (calls && whole) calls->insert(calls->end(), called.begin(), called.end());
    return reached;
}

const std::vector<std::uintptr_t>& ModuleCode::Entries() const {
    std::call_once(entriesOnce_, [this] {
        const cameraunlock::memory::ModuleMap& map = Map();
        const cameraunlock::memory::ProcessMemory mem;
        std::vector<std::uintptr_t> found, strong;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(map.base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(map.base + dos->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (dir.VirtualAddress && dir.Size) {
            const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(map.base + dir.VirtualAddress);
            const auto* functions = reinterpret_cast<const std::uint32_t*>(map.base + exports->AddressOfFunctions);
            for (DWORD i = 0; i < exports->NumberOfFunctions; ++i)
                if (map.InCode(map.base + functions[i])) found.push_back(map.base + functions[i]);
        }
        strong = found;
        // An E8 byte is also found inside other instructions (83 E8 ib is
        // sub eax, imm8), so a call target is strong only where two calls
        // name it.
        std::vector<std::uintptr_t> called;
        for (const cameraunlock::memory::Range& r : map.code) {
            const std::vector<char> bytes = ReadRange(mem, r);
            for (std::size_t i = 0; i + 5 <= bytes.size(); ++i) {
                if (static_cast<std::uint8_t>(bytes[i]) != 0xE8) continue;
                std::int32_t rel;
                std::memcpy(&rel, bytes.data() + i + 1, 4);
                const std::uintptr_t to = r.begin + i + 5 + rel;
                if (map.InCode(to) && EndsBefore(mem, map, to)) called.push_back(to);
            }
        }
        std::sort(called.begin(), called.end());
        for (std::size_t i = 0; i < called.size(); ++i) {
            if (i > 0 && called[i] == called[i - 1]) continue;
            found.push_back(called[i]);
            if (i + 1 < called.size() && called[i + 1] == called[i]) strong.push_back(called[i]);
        }
        // A vtable's slots: the code pointers after a word that points at a
        // complete object locator (signature 0, its type and hierarchy
        // descriptors in the module). Only words that are pointers count, here
        // and in the data below.
        const PointerWords words(mem, map);
        for (const cameraunlock::memory::Range& r : map.readonly) {
            const std::vector<char> bytes = ReadRange(mem, r);
            for (std::size_t i = (4 - (r.begin - map.base) % 4) % 4; i + 8 <= bytes.size(); i += 4) {
                std::uint32_t locator;
                std::memcpy(&locator, bytes.data() + i, 4);
                std::uint32_t col[5] = {};
                if (!map.InModule(locator) || !words.At(r.begin + i) || !mem.Read(locator, col, sizeof col) || col[0] != 0 ||
                    !map.InModule(col[3]) || !map.InModule(col[4]))
                    continue;
                // The type descriptor's name, and the hierarchy's signature
                // and base count, as a real locator has them.
                char name[3] = {};
                std::uint32_t hierarchy[3] = {};
                if (!mem.Read(col[3] + 8, name, sizeof name) || std::memcmp(name, ".?A", 3) != 0 ||
                    !mem.Read(col[4], hierarchy, sizeof hierarchy) || hierarchy[0] != 0 || hierarchy[2] == 0 || hierarchy[2] > 1024)
                    continue;
                for (std::size_t k = i + 4; k + 4 <= bytes.size(); k += 4) {
                    std::uint32_t slot;
                    std::memcpy(&slot, bytes.data() + k, 4);
                    if (!map.InCode(slot) || !words.At(r.begin + k)) break;
                    found.push_back(slot);
                    strong.push_back(slot);
                }
            }
        }
        std::vector<cameraunlock::memory::Range> data = map.readonly;
        data.insert(data.end(), map.writable.begin(), map.writable.end());
        for (const cameraunlock::memory::Range& r : data) {
            const std::vector<char> bytes = ReadRange(mem, r);
            for (std::size_t i = (4 - (r.begin - map.base) % 4) % 4; i + 4 <= bytes.size(); i += 4) {
                std::uint32_t to;
                std::memcpy(&to, bytes.data() + i, 4);
                if (map.InCode(to) && words.At(r.begin + i) && EndsBefore(mem, map, to)) found.push_back(to);
            }
        }
        std::sort(found.begin(), found.end());
        found.erase(std::unique(found.begin(), found.end()), found.end());
        std::sort(strong.begin(), strong.end());
        strong.erase(std::unique(strong.begin(), strong.end()), strong.end());
        // A call one decoded instruction makes, in the code of a function
        // already strong, names a function's start too, though it is the only
        // call and the bytes before it are no function's end (a call that
        // never returns, with no padding after it): walked until nothing more
        // is added.
        std::vector<std::uintptr_t> next = strong;
        while (!next.empty()) {
            std::vector<std::uintptr_t> calls;
            for (const std::uintptr_t e : next) Walk(map, e, strong, &calls);
            next.clear();
            for (const std::uintptr_t to : calls)
                if (map.InCode(to) && !std::binary_search(strong.begin(), strong.end(), to)) next.push_back(to);
            std::sort(next.begin(), next.end());
            next.erase(std::unique(next.begin(), next.end()), next.end());
            std::vector<std::uintptr_t> merged;
            std::merge(strong.begin(), strong.end(), next.begin(), next.end(), std::back_inserter(merged));
            strong = std::move(merged);
            merged.clear();
            std::set_union(found.begin(), found.end(), next.begin(), next.end(), std::back_inserter(merged));
            found = std::move(merged);
        }
        entries_ = std::move(found);
        strong_ = std::move(strong);
    });
    return entries_;
}

const ModuleCode::Reached& ModuleCode::From(std::uintptr_t entry) const {
    Entries();
    std::lock_guard<std::mutex> lock(mutex_);
    std::unique_ptr<Reached>& slot = reached_[entry];
    if (!slot) slot = std::make_unique<Reached>(Walk(Map(), entry, strong_, nullptr));
    return *slot;
}

std::uintptr_t ModuleCode::RootOf(std::uintptr_t at) const {
    if (!Map().InCode(at)) return 0;
    const std::vector<std::uintptr_t>& entries = Entries();
    // The nearest entry whose code reaches `at`. One known only from a
    // pointer in data may be a label inside an earlier entry's code, which
    // the walk does not reach (an SEH handler or filter is reached through
    // the scope table): then that entry is the root if its code reaches `at`
    // too, and none can be told if not.
    const auto strong = [&](std::uintptr_t e) { return std::binary_search(strong_.begin(), strong_.end(), e); };
    auto it = std::upper_bound(entries.begin(), entries.end(), at);
    std::uintptr_t root = 0;
    for (std::size_t n = 0; it != entries.begin() && n < kMostEntriesBack; ++n) {
        --it;
        if (at - *it > kMostBytesBack) break;
        const Reached& r = From(*it);
        if (!r.whole || r.runs.empty()) continue;
        if (!root) {
            if (!InRuns(r.runs, at)) continue;
            root = *it;
        } else if (r.runs.front().begin < root && root < r.runs.back().end) {
            if (!InRuns(r.runs, at)) return 0;
            root = *it;
        } else {
            continue;
        }
        if (strong(root)) return root;
    }
    return root;
}

cameraunlock::memory::Range ModuleCode::PartAt(std::uintptr_t at) const {
    const std::uintptr_t root = RootOf(at);
    if (!root) return {};
    const std::vector<cameraunlock::memory::Range>& runs = From(root).runs;
    const auto it = std::upper_bound(runs.begin(), runs.end(), at, [](std::uintptr_t a, const cameraunlock::memory::Range& r) { return a < r.begin; });
    return *std::prev(it);
}

std::vector<cameraunlock::memory::Range> ModuleCode::Parts(std::uintptr_t root) const {
    const Reached& r = From(root);
    return r.whole ? r.runs : std::vector<cameraunlock::memory::Range>{};
}

#endif

bool MayWrite(const Insn& in, int r) {
    if (in.error) return true;
    if (in.call) return r == kRax || r == kRcx || r == kRdx || (r >= 8 && r <= 11);
    if (in.map == 0 && in.opcode >= 0xE0 && in.opcode <= 0xE2) return r == kRcx;  // loop, loope, loopne count down ecx
    if (in.jump || in.ret) return false;
    const int ext = in.reg & 7;  // a group opcode's extension
    const bool rm = in.modrm && in.mod == 3 && in.rm == r;
    const bool reg = in.modrm && in.reg == r;
    const std::uint8_t o = in.opcode;
    if (in.map == 0) {
        if (o >= 0x50 && o <= 0x57) return false;  // push
        if (kPointerSize == 4 && o >= 0x40 && o <= 0x4F) return (o & 7) == r;  // inc and dec r32 (REX prefixes on x64)
        if ((o >= 0x58 && o <= 0x5F) || (o >= 0xB0 && o <= 0xBF)) return in.opreg == r;
        if (o >= 0x90 && o <= 0x97) return in.opreg != 0 && (r == kRax || r == in.opreg);  // xchg; 90 alone is nop
        if (o >= 0xD8 && o <= 0xDF) return o == 0xDF && in.mod == 3 && ext == 4 && r == kRax;  // x87: only fnstsw ax writes one
        switch (o) {
            case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19:
            case 0x20: case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0x88: case 0x89:
            case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xC6: case 0xC7: case 0x8F:
                return rm;
            case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
            case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x63: case 0x69:
            case 0x6B: case 0x8A: case 0x8B: case 0x8D:
                return reg;
            case 0x86: case 0x87: return reg || rm;
            case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x84: case 0x85:
            case 0xA8: case 0xA9: case 0x68: case 0x6A: case 0xF4: case 0xF5: case 0xF8: case 0xF9: case 0xFC: case 0xFD:
                return false;
            case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C: case 0x1D:
            case 0x24: case 0x25: case 0x2C: case 0x2D: case 0x34: case 0x35: case 0xA0: case 0xA1: case 0x98:
                return r == kRax;
            case 0x99: return r == kRdx;
            case 0x80: case 0x81: case 0x83: return ext != 7 && rm;
            case 0xF6: case 0xF7:
                if (ext <= 1) return false;
                if (ext <= 3) return rm;
                return r == kRax || r == kRdx;
            case 0xFE: case 0xFF:
                if (ext <= 1) return rm;
                return ext != 6;
            case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
                return r == kRsi || r == kRdi || r == kRcx || r == kRax;
            case 0xC8: case 0xC9: return r == kRbp;
            default: return true;
        }
    }
    if (in.map == 1) {
        if (!in.vex && (o == 0x38 || o == 0x3A)) return true;  // a three-byte legacy opcode this decoder does not split
        if (o >= 0x40 && o <= 0x4F) return reg;               // cmov
        if (o >= 0x90 && o <= 0x9F) return rm;                // setcc
        if (o >= 0xC8 && o <= 0xCF) return in.opreg == r;     // bswap
        if (o == 0x0D || (o >= 0x18 && o <= 0x1F)) return false;  // prefetch, hint nops
        switch (o) {
            case 0x02: case 0x03: case 0x2C: case 0x2D: case 0x50: case 0xAF: case 0xB2: case 0xB4: case 0xB5:
            case 0xB6: case 0xB7: case 0xB8: case 0xBC: case 0xBD: case 0xBE: case 0xBF: case 0xC5: case 0xD7:
                return reg;
            case 0x00: case 0xA4: case 0xA5: case 0xAB: case 0xAC: case 0xAD: case 0xB3: case 0xBA: case 0xBB:
                return rm;
            case 0xB0: case 0xB1: return rm || r == kRax;
            case 0xC0: case 0xC1: return rm || reg;
            case 0x7E: return in.pp != 2 && rm;  // movd/movq r/m, xmm; F3 7E is movq xmm, xmm/m64
            case 0xAE: return in.mod == 3 && in.pp == 2 && rm;  // rdfsbase and the like
            case 0x31: case 0x33: return r == kRax || r == kRdx;
            case 0xA2: return r == kRax || r == kRbx || r == kRcx || r == kRdx;
            case 0xA0: case 0xA1: case 0xA3: case 0xA8: case 0xA9: case 0x0B: return false;
            default: return !VectorOnly(o);
        }
    }
    if (in.map == 2) return o >= 0xF0;  // BMI and the like; the rest are vector forms
    if (in.map == 3) {
        if (o >= 0x14 && o <= 0x17) return rm;      // pextrb/w/d/q, extractps
        if (o >= 0x60 && o <= 0x63) return r == kRcx;  // pcmpestri, pcmpistri
        if (o == 0xF0) return reg;                  // rorx
        return false;
    }
    return true;
}

std::vector<std::int64_t> MemberChain(const cameraunlock::memory::Memory& mem, std::uintptr_t function) {
    int current = kRcx;
    std::vector<std::int64_t> chain;
    // Set once the getter reads the member itself. A vector getter reads its
    // components in any order (z first, then x and y as one load), so the
    // member starts at the lowest offset read before it returns.
    bool member = false;
    std::uintptr_t at = function;
    for (int i = 0; i < 24; ++i) {
        const Insn in = Decode(mem, at);
        if (in.error) throw std::runtime_error("the code at " + Hex(at) + " does not decode");
        if (in.Memory() && !in.ripRelative && in.base == current && in.index < 0) {
            // mov r64, [current + d]: a pointer the getter goes through.
            const bool loadsPointer = !in.vex && in.map == 0 && in.opcode == 0x8B && in.word;
            if (member) {
                chain.back() = std::min(chain.back(), in.disp);
            } else {
                chain.push_back(in.disp);
                if (loadsPointer) current = in.reg;
                else member = true;
            }
        } else if (in.ret || in.jump || in.call) {
            if (!chain.empty()) return chain;
            throw std::runtime_error("the function at " + Hex(function) + " reads nothing through this before " +
                                     (in.ret ? "it returns" : "it branches"));
        }
        at += in.len;
    }
    throw std::runtime_error("the function at " + Hex(function) + " is longer than a getter");
}

std::uintptr_t FirstGlobal(const cameraunlock::memory::Memory& mem, std::uintptr_t function) {
    std::uintptr_t at = function;
    for (int i = 0; i < 24; ++i) {
        const Insn in = Decode(mem, at);
        if (in.error) throw std::runtime_error("the code at " + Hex(at) + " does not decode");
        if (in.ripRelative) return in.ripTarget;
        if (in.ret || in.jump || in.call)
            throw std::runtime_error("the function at " + Hex(function) + " reads no global before it " +
                                     (in.ret ? "returns" : "branches"));
        at += in.len;
    }
    throw std::runtime_error("the function at " + Hex(function) + " reads no global in its first instructions");
}

namespace {

// `add rsp, n` or a `pop` of a callee-saved register: the frame a function
// takes down before a tail jump, which leaves the jump's arguments as they were.
bool TakesDownFrame(const Insn& in) {
    if (in.vex || in.map != 0) return false;
    if (in.opcode >= 0x58 && in.opcode <= 0x5F) {
        const int r = in.opreg;
        return r == kRbx || r == kRbp || r == kRsi || r == kRdi || (kPointerSize == 8 && r >= 12);
    }
    return (in.opcode == 0x81 || in.opcode == 0x83) && in.mod == 3 && (in.reg & 7) == 0 && in.rm == kRsp;
}

}  // namespace

std::vector<CallSite> CallSites(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t target) {
    std::vector<CallSite> out;
    for (const cameraunlock::memory::Range& r : map.code) {
        const std::size_t size = r.end - r.begin;
        std::vector<std::uint8_t> bytes(size);
        if (!mem.Read(r.begin, bytes.data(), size)) throw std::runtime_error("the code section at " + Hex(r.begin) + " does not read");
        for (std::size_t i = 0; i + 5 <= size; ++i) {
            if (bytes[i] != 0xE8 && bytes[i] != 0xE9) continue;
            std::int32_t rel;
            std::memcpy(&rel, &bytes[i + 1], 4);
            if (r.begin + i + 5 + rel != target) continue;
            const std::uintptr_t at = r.begin + i;
            CallSite site;
            site.at = at;
            site.jump = bytes[i] == 0xE9;
            const cameraunlock::memory::Range part = codeMap.PartAt(at);
            if (part.begin == part.end) {
                // A leaf function has no unwind entry (and a 32-bit image has
                // none at all), so where it starts is not known: a static
                // instance's initializer is `lea rcx, [rip+g]; jmp ctor` with
                // nothing else, or `mov ecx, g; jmp ctor` on x86. Kept only when
                // the 7 bytes (5 on x86) before decode as one instruction that
                // ends at the call.
                constexpr std::size_t kBack = kPointerSize == 8 ? 7 : 5;
                if (i < kBack) continue;
                const Insn prev = Decode(mem, at - kBack);
                if (prev.error || prev.len != kBack) continue;
                site.previous = prev;
                site.hasPrevious = true;
                out.push_back(site);
                continue;
            }
            // Only a call the function's own instructions reach is one.
            site.function = codeMap.RootOf(at);
            Insn last;
            bool hasLast = false;
            const std::uintptr_t stopped = Walk(mem, part.begin, at + 1, [&](std::uintptr_t a, const Insn& in) {
                if (a == at) return false;
                if (site.jump && TakesDownFrame(in)) return true;
                last = in;
                hasLast = true;
                return true;
            });
            if (stopped != at) continue;
            site.previous = last;
            site.hasPrevious = hasLast;
            out.push_back(site);
        }
    }
    return out;
}

bool Calls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function, std::uintptr_t target) {
    for (const cameraunlock::memory::Range& part : codeMap.Parts(function)) {
        bool found = false;
        Walk(mem, part.begin, part.end, [&](std::uintptr_t, const Insn& in) {
            if (in.call && in.branchTarget == target) found = true;
            return !found;
        });
        if (found) return true;
    }
    return false;
}

namespace {

struct PairCall {
    std::uintptr_t returnsTo;
    bool second;
    int object;  // the register a call keeps that `this` came from, or -1
};

// The calls to `read` and `write` in each function of the module that calls `read`, direct or through
// its import table.
std::vector<std::vector<PairCall>> PairCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map,
                                                 const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t read, std::uintptr_t write) {
    if (kPointerSize != 8) throw std::runtime_error("the calls are only found in 64-bit code");
    std::set<std::uintptr_t> functions;
    // Another module reaches them through its import table, and may be one whose code does not read.
    if (map.InModule(read))
        for (const CallSite& site : CallSites(mem, map, codeMap, read))
            if (site.function) functions.insert(site.function);
    std::map<std::uintptr_t, std::uintptr_t> imports;  // import table entry, target
    for (const cameraunlock::memory::Range& r : map.readonly) {
        std::vector<std::uintptr_t> words((r.end - r.begin) / kPointerSize);
        if (words.empty() || !mem.Read(r.begin, words.data(), words.size() * kPointerSize)) continue;
        for (std::size_t i = 0; i < words.size(); ++i)
            if (words[i] == read || words[i] == write) imports[r.begin + i * kPointerSize] = words[i];
    }
    if (!imports.empty())
        for (const cameraunlock::memory::Range& r : map.code) {
            std::vector<std::uint8_t> bytes(r.end - r.begin);
            if (!mem.Read(r.begin, bytes.data(), bytes.size())) throw std::runtime_error("the code section at " + Hex(r.begin) + " does not read");
            for (std::size_t i = 0; i + 6 <= bytes.size(); ++i) {
                if (bytes[i] != 0xFF || bytes[i + 1] != 0x15) continue;
                std::int32_t operand;
                std::memcpy(&operand, &bytes[i + 2], 4);
                const auto entry = imports.find(kPointerSize == 8 ? r.begin + i + 6 + operand : static_cast<std::uint32_t>(operand));
                if (entry == imports.end() || entry->second != read) continue;
                const cameraunlock::memory::Range part = codeMap.PartAt(r.begin + i);
                if (part.begin != part.end) functions.insert(codeMap.RootOf(r.begin + i));
            }
        }

    const auto target = [&](const Insn& in) -> std::uintptr_t {
        if (in.branchTarget) return in.branchTarget;
        const auto entry = in.ripRelative ? imports.find(in.ripTarget) : imports.end();
        return entry == imports.end() ? 0 : entry->second;
    };
    std::vector<std::vector<PairCall>> out;
    for (const std::uintptr_t function : functions) {
        std::vector<PairCall>& calls = out.emplace_back();
        for (const cameraunlock::memory::Range& part : codeMap.Parts(function)) {
            constexpr int kThis = 1;  // rcx
            int object = -1;          // the register that holds what rcx does
            const std::uintptr_t stopped = Walk(mem, part.begin, part.end, [&](std::uintptr_t at, const Insn& in) {
                const bool move = !in.vex && in.map == 0 && in.word && in.modrm && in.mod == 3 && (in.opcode == 0x8B || in.opcode == 0x89);
                if (move && (in.reg == kThis || in.rm == kThis)) object = in.reg == kThis ? in.rm : in.reg;
                else if (!in.vex && in.map == 0 && in.modrm && in.reg == kThis && (in.opcode == 0x8B || in.opcode == 0x8D)) object = -1;
                if ((in.call || in.jump) && !in.conditional) {
                    const std::uintptr_t to = target(in);
                    if (to == write || (to == read && in.call)) calls.push_back({at + in.len, to == write, NonVolatile(object) ? object : -1});
                    object = -1;
                }
                return true;
            });
            if (stopped < part.end) throw std::runtime_error("the instruction at " + Hex(stopped) + " does not decode");
        }
    }
    return out;
}

}  // namespace

std::vector<std::uintptr_t> EasingReads(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map,
                                        const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t read, std::uintptr_t write) {
    std::vector<std::uintptr_t> out;
    for (const std::vector<PairCall>& calls : PairCalls(mem, map, codeMap, read, write))
        for (auto it = calls.begin(); it != calls.end(); ++it)
            if (!it->second && it->object >= 0 &&
                std::any_of(it, calls.end(), [&](const PairCall& c) { return c.second && c.object == it->object; }))
                out.push_back(it->returnsTo);
    return out;
}

std::vector<std::uintptr_t> CallsBeside(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map,
                                        const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t fn, std::uintptr_t beside) {
    std::vector<std::uintptr_t> out;
    for (const std::vector<PairCall>& calls : PairCalls(mem, map, codeMap, fn, beside)) {
        if (std::none_of(calls.begin(), calls.end(), [](const PairCall& c) { return c.second; })) continue;
        for (const PairCall& c : calls)
            if (!c.second) out.push_back(c.returnsTo);
    }
    return out;
}

std::vector<std::uintptr_t> DirectCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function) {
    const Listing l = Read(mem, codeMap, function);
    std::vector<std::uintptr_t> out;
    for (const Insn& in : l.insn)
        if (in.call && in.branchTarget && std::find(out.begin(), out.end(), in.branchTarget) == out.end()) out.push_back(in.branchTarget);
    return out;
}

std::vector<std::uintptr_t> ConstructedGlobals(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap,
                                               std::uintptr_t ctor) {
    std::vector<std::uintptr_t> out;
    for (const CallSite& site : CallSites(mem, map, codeMap, ctor)) {
        const Insn& p = site.previous;
        // lea rcx, [rip + global]; on x86 mov ecx, global
        const bool leaRcx = site.hasPrevious && !p.vex && p.map == 0 && p.opcode == 0x8D && p.word && p.reg == 1 && p.ripRelative;
        const bool movEcx = kPointerSize == 4 && site.hasPrevious && !p.vex && p.map == 0 && p.opcode == 0xB9 && p.hasImm;
        const std::uintptr_t global = leaRcx ? p.ripTarget : movEcx ? static_cast<std::uintptr_t>(p.imm) : 0;
        if (global && std::find(out.begin(), out.end(), global) == out.end()) out.push_back(global);
    }
    return out;
}

bool ChainHasAny(const std::vector<std::string>& chain, const std::vector<std::string>& names) {
    for (const std::string& c : chain)
        if (std::find(names.begin(), names.end(), c) != names.end()) return true;
    return false;
}

namespace {

// ClassChain of an object whose vtable is at `vtable`; `whole` says whether
// every class in it read.
std::vector<std::string> ChainOf(const cameraunlock::memory::Memory& mem, std::uintptr_t vtable, bool& whole) {
    struct Col {
        std::uint32_t signature, offset, cdOffset;
        std::int32_t typeDescriptor, classDescriptor, self;
    };
    struct Hierarchy {
        std::uint32_t signature, attributes, count;
        std::int32_t baseArray;
    };
    std::vector<std::string> out;
    whole = false;
    const std::uintptr_t colAt = mem.Ptr(vtable - kPointerSize);
    Col col{};
    // x86's locator is 20 bytes: no `self`.
    if (!colAt || !mem.Read(colAt, &col, kPointerSize == 8 ? sizeof(col) : sizeof(col) - 4) || col.signature != kLocatorSignature)
        return out;
    // x64 refers by RVA from the module's base; x86 by address in this process.
    const std::uintptr_t base = kPointerSize == 8 ? colAt - static_cast<std::uintptr_t>(col.self) : 0;
    Hierarchy h{};
    if (!mem.Get(base + col.classDescriptor, h) || h.count > 128) return out;
    for (std::uint32_t k = 0; k < h.count; ++k) {
        std::uint32_t descriptor = 0, type = 0;
        if (!mem.Get(base + h.baseArray + 4ull * k, descriptor) || !mem.Get(base + descriptor, type)) return out;
        // ".?AVCActor@@", ".?AUName@Space@@" for Space::Name.
        std::string name = mem.Ascii(base + type + kTypeName, 512);
        if (name.size() < 6 || name.compare(0, 3, ".?A") != 0 || name.compare(name.size() - 2, 2, "@@") != 0) return out;
        name = name.substr(4, name.size() - 6);
        std::vector<std::string> parts;
        for (std::size_t at = 0;;) {
            const std::size_t sep = name.find('@', at);
            parts.push_back(name.substr(at, sep == std::string::npos ? std::string::npos : sep - at));
            if (sep == std::string::npos) break;
            at = sep + 1;
        }
        std::string qualified;
        for (std::size_t i = parts.size(); i-- > 0;) qualified += parts[i] + (i ? "::" : "");
        out.push_back(qualified);
    }
    whole = true;
    return out;
}

}  // namespace

std::vector<std::string> ClassChain(const cameraunlock::memory::Memory& mem, std::uintptr_t object) {
    const std::uintptr_t vtable = mem.Ptr(object);
    bool whole = false;
    return vtable ? ChainOf(mem, vtable, whole) : std::vector<std::string>{};
}

const std::vector<std::string>& ClassChains::Of(const cameraunlock::memory::Memory& mem, std::uintptr_t object) {
    const std::uintptr_t vtable = mem.Ptr(object);
    uncached_.clear();
    if (!vtable) return uncached_;
    const std::uintptr_t locator = mem.Ptr(vtable - kPointerSize);
    if (const auto it = byVtable_.find(vtable); it != byVtable_.end() && it->second.locator == locator) return it->second.chain;
    bool whole = false;
    std::vector<std::string> chain = ChainOf(mem, vtable, whole);
    if (!whole) {
        uncached_ = std::move(chain);
        return uncached_;
    }
    if (byVtable_.size() >= 4096) byVtable_.clear();
    Read& r = byVtable_[vtable];
    r = {locator, std::move(chain)};
    return r.chain;
}

std::vector<std::uintptr_t> Strings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& text) {
    return Find(mem, map.readonly, text + std::string(1, '\0'));
}

std::vector<CodeUse> Uses(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t target) {
    const PointerWords words(mem, map);
    std::vector<CodeUse> out;
    std::map<std::uintptr_t, std::uintptr_t> decodedTo;  // a walked part's start, and where its decoding stopped
    for (const cameraunlock::memory::Range& r : map.code) {
        const std::vector<char> bytes = ReadRange(mem, r);
        for (std::size_t i = 0; i + 4 <= bytes.size(); ++i) {
            std::int32_t rel;
            std::memcpy(&rel, bytes.data() + i, 4);
            const std::uintptr_t pos = r.begin + i;
            // The displacement ends the instruction, or comes before an immediate of 1, 2 or 4 bytes.
            bool candidate = false;
            if constexpr (kPointerSize == 8) {
                for (const int tail : {0, 1, 2, 4}) candidate = candidate || pos + 4 + tail + rel == target;
            } else {
                candidate = static_cast<std::uint32_t>(rel) == target && words.At(pos);  // an absolute address
            }
            if (!candidate) continue;
            const cameraunlock::memory::Range part = codeMap.PartAt(pos);
            if (part.begin == part.end) {
                // No unwind entry covers it: an instruction of a leaf function
                // may start a few bytes back.
                for (std::uintptr_t back = kPointerSize == 8 ? 2 : 1; back <= 7 && back <= i; ++back) {
                    const Insn in = Decode(mem, pos - back);
                    if (!in.error && Names(mem, words, pos - back, in, target) && pos - back + in.len >= pos + 4) {
                        out.push_back({pos - back, 0});
                        break;
                    }
                }
                continue;
            }
            auto walked = decodedTo.find(part.begin);
            if (walked == decodedTo.end()) {
                const std::uintptr_t function = codeMap.RootOf(pos);
                walked = decodedTo.emplace(part.begin, Walk(mem, part.begin, part.end, [&](std::uintptr_t a, const Insn& in) {
                    if (Names(mem, words, a, in, target)) out.push_back({a, function});
                    return true;
                })).first;
            }
            // A function can keep a jump table among its code, which does not
            // decode. Four bytes that only look like a use are common, so the
            // part is refused only when one lies past where decoding stopped.
            if (walked->second < part.end && pos + 4 > walked->second) throw std::runtime_error("the code at " + Hex(walked->second) + " does not decode");
        }
    }
    return out;
}

std::vector<MemberCall> MemberCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function) {
    const Listing l = Read(mem, codeMap, function);
    RefuseTableJumps(l, function);
    const std::vector<std::uint32_t> mask = ThisMasks(l);
    std::vector<MemberCall> out;
    bool loaded = false;  // rcx holds this + offset
    std::int64_t offset = 0;
    for (std::size_t i = 0; i < l.insn.size(); ++i) {
        const Insn& in = l.insn[i];
        if (i > 0 && l.labels.count(l.at[i])) loaded = false;
        const bool tail = in.jump && !in.conditional && in.branchTarget &&
                          std::find(l.at.begin(), l.at.end(), in.branchTarget) == l.at.end();
        if ((in.call || tail) && in.branchTarget) {
            if (loaded && offset != 0) out.push_back({offset, in.branchTarget});
            loaded = false;
            continue;
        }
        if (!in.vex && in.map == 0 && in.opcode == 0x8D && in.word && in.reg == kRcx && ThisOperand(in, mask[i])) {
            loaded = true;
            offset = in.disp;
            continue;
        }
        // add rcx, n while rcx is `this`
        if (!in.vex && in.map == 0 && (in.opcode == 0x81 || in.opcode == 0x83) && (in.reg & 7) == 0 && in.word && in.mod == 3 &&
            in.rm == kRcx && ((mask[i] >> kRcx) & 1)) {
            loaded = true;
            offset = in.opcode == 0x83 ? static_cast<std::int8_t>(in.imm) : static_cast<std::int32_t>(in.imm);
            continue;
        }
        if (in.call || in.jump || in.ret || MayWrite(in, kRcx)) loaded = false;
    }
    return out;
}

std::vector<std::int64_t> ReadsAfter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, const PointerWords& words, std::uintptr_t function,
                                     const std::vector<std::uintptr_t>& targets) {
    const Listing l = Read(mem, codeMap, function);
    RefuseTableJumps(l, function);
    const std::vector<std::uint32_t> mask = ThisMasks(l);
    std::vector<std::size_t> loads;
    for (std::size_t i = 0; i < l.insn.size(); ++i)
        for (const std::uintptr_t t : targets)
            if (Names(mem, words, l.at[i], l.insn[i], t)) {
                loads.push_back(i);
                break;
            }
    if (loads.size() != 1)
        throw std::runtime_error(std::to_string(loads.size()) + " instructions of the function at " + Hex(function) +
                                 " load the string; this needs one");
    std::vector<std::int64_t> out;
    for (std::size_t i = loads.front() + 1; i < l.insn.size(); ++i) {
        const Insn& in = l.insn[i];
        if (l.labels.count(l.at[i]) || in.jump || in.ret)
            throw std::runtime_error("the function at " + Hex(function) + " branches at " + Hex(l.at[i]) +
                                     " before the call the string is passed to");
        if (in.call) return out;
        if (LoadsFloat(in) && ThisOperand(in, mask[i]) && std::find(out.begin(), out.end(), in.disp) == out.end()) out.push_back(in.disp);
    }
    throw std::runtime_error("the function at " + Hex(function) + " makes no call after it loads the string");
}

std::vector<std::uint64_t> SavedThenClearedBits(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t global) {
    // Only the uses and the few instructions after a load are decoded, not the
    // whole function: a function that switches can keep its jump table among
    // its code, which does not decode. A use in code with no function (an x64
    // leaf with no unwind entry) is passed over.
    std::map<std::uintptr_t, std::set<std::uint64_t>> saved, cleared;
    for (const CodeUse& u : Uses(mem, map, codeMap, global)) {
        if (!u.function) continue;
        const Insn in = Decode(mem, u.at);
        if (in.error) throw std::runtime_error("the code at " + Hex(u.at) + " does not decode");
        if (in.vex || in.map != 0 || !in.ripRelative || in.ripTarget != global) continue;
        if (in.opcode == 0x8B && !in.rexW && in.Memory()) {
            std::uintptr_t at = u.at + in.len;
            for (int j = 0; j < 3; ++j) {
                const Insn shr = Decode(mem, at);
                if (shr.error) throw std::runtime_error("the code at " + Hex(at) + " does not decode");
                // shr r32, n; a shift by one is D1 /5, with no immediate.
                const bool shift = !shr.vex && shr.map == 0 && (shr.reg & 7) == 5 && shr.mod == 3 && shr.rm == in.reg;
                if (shift && shr.opcode == 0xC1 && shr.hasImm && shr.imm < 32) {
                    saved[u.function].insert(std::uint64_t{1} << shr.imm);
                    break;
                }
                if (shift && shr.opcode == 0xD1) {
                    saved[u.function].insert(std::uint64_t{1} << 1);
                    break;
                }
                if (shr.jump || shr.ret || MayWrite(shr, in.reg)) break;
                at += shr.len;
            }
        }
        if ((in.opcode == 0x81 || in.opcode == 0x83) && (in.reg & 7) == 4 && in.Memory() && !in.rexW && in.hasImm) {
            const std::uint32_t mask = in.opcode == 0x83 ? static_cast<std::uint32_t>(static_cast<std::int8_t>(in.imm))
                                                         : static_cast<std::uint32_t>(in.imm);
            cleared[u.function].insert(static_cast<std::uint32_t>(~mask));
        }
    }
    std::vector<std::uint64_t> out;
    for (const auto& [function, bits] : saved)
        for (const std::uint64_t bit : bits)
            if (cleared[function].count(bit) && std::find(out.begin(), out.end(), bit) == out.end()) out.push_back(bit);
    return out;
}

std::vector<std::int64_t> VirtualCallMembers(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function) {
    const Listing l = Read(mem, codeMap, function);
    RefuseTableJumps(l, function);
    const std::vector<std::uint32_t> mask = ThisMasks(l);
    // What each register holds: a member object read through `this`, that
    // object's vtable, or one of its slots, with the member's offset.
    enum class Holds { Nothing, Object, Vtable, Slot };
    Holds holds[16];
    std::int64_t member[16] = {};
    std::fill(std::begin(holds), std::end(holds), Holds::Nothing);
    std::vector<std::int64_t> out;
    const auto record = [&](std::int64_t m) {
        if (holds[kRcx] == Holds::Object && member[kRcx] == m && std::find(out.begin(), out.end(), m) == out.end()) out.push_back(m);
    };
    for (std::size_t i = 0; i < l.insn.size(); ++i) {
        const Insn& in = l.insn[i];
        if (i > 0 && l.labels.count(l.at[i])) std::fill(std::begin(holds), std::end(holds), Holds::Nothing);
        const bool indirect = !in.vex && in.map == 0 && in.opcode == 0xFF && ((in.reg & 7) == 2 || (in.reg & 7) == 4);
        if (indirect && in.mod == 3 && holds[in.rm] == Holds::Slot) record(member[in.rm]);
        if (indirect && in.Memory() && !in.ripRelative && in.index < 0 && in.base >= 0 && holds[in.base] == Holds::Vtable)
            record(member[in.base]);
        Holds next = Holds::Nothing;
        std::int64_t of = 0;
        if (!in.vex && in.map == 0 && in.opcode == 0x8B && in.word && in.Memory() && !in.ripRelative && in.index < 0 && in.base >= 0) {
            if (ThisOperand(in, mask[i])) {
                next = Holds::Object;
                of = in.disp;
            } else if (holds[in.base] == Holds::Object && in.disp == 0) {
                next = Holds::Vtable;
                of = member[in.base];
            } else if (holds[in.base] == Holds::Vtable) {
                next = Holds::Slot;
                of = member[in.base];
            }
        }
        for (int r = 0; r < 16; ++r)
            if (MayWrite(in, r)) holds[r] = Holds::Nothing;
        if (in.jump || in.ret) std::fill(std::begin(holds), std::end(holds), Holds::Nothing);
        if (next != Holds::Nothing) {
            holds[in.reg] = next;
            member[in.reg] = of;
        }
    }
    return out;
}

std::vector<std::uint64_t> ImmediatesBeforeCall(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap,
                                                const std::vector<std::uintptr_t>& strings) {
    const PointerWords words(mem, map);
    std::vector<std::uint64_t> out;
    for (const std::uintptr_t text : strings)
        for (const CodeUse& u : Uses(mem, map, codeMap, text)) {
            if (!u.function) throw std::runtime_error("the code at " + Hex(u.at) + " that loads the string is in no function");
            const Listing l = Read(mem, codeMap, u.function);
            const auto load = std::find(l.at.begin(), l.at.end(), u.at);
            if (load == l.at.end()) throw std::runtime_error("the load at " + Hex(u.at) + " is not an instruction of its function");
            bool found = false;
            for (std::size_t i = static_cast<std::size_t>(load - l.at.begin()) + 1; i + 1 < l.insn.size() && !found; ++i) {
                const Insn& in = l.insn[i];
                if (l.labels.count(l.at[i]) || in.jump || in.ret) break;
                for (const std::uintptr_t other : strings)
                    if (Names(mem, words, l.at[i], in, other)) throw std::runtime_error("the code at " + Hex(l.at[i]) + " loads the string again first");
                const Insn& call = l.insn[i + 1];
                // ecx is `this` for a thiscall, not a number handed with the name.
                if (!in.vex && in.map == 0 && in.opcode >= 0xB8 && in.opcode <= 0xBF && in.hasImm && in.opreg != kRcx && in.opreg != kRsp &&
                    call.call && call.branchTarget) {
                    if (std::find(out.begin(), out.end(), in.imm) == out.end()) out.push_back(in.imm);
                    found = true;
                }
            }
            if (!found)
                throw std::runtime_error("after the load at " + Hex(u.at) + " no mov r32, immediate comes right before a call");
        }
    return out;
}

std::int64_t SwitchCaseFloat(const cameraunlock::memory::Memory& mem, std::uintptr_t function, std::uint64_t index,
                             const std::function<std::optional<std::uintptr_t>(std::uintptr_t word)>& codeAt) {
    // `this` is ecx (rcx), and the registers `mov r, ecx` copies it to, until
    // something else writes them.
    std::uint32_t self = 1u << kRcx;
    // What last wrote each register before the switch: the index must be the
    // number argument as it was passed, loaded from the stack (x86) or still
    // in edx (x64), with nothing added to it.
    std::optional<Insn> writer[16];
    bool compared = false, bounded = false;
    int indexReg = -1;
    std::uint64_t cases = 0;
    std::uintptr_t table = 0;
    std::uintptr_t at = function;
    for (int n = 0; n < 32; ++n) {
        const Insn in = Decode(mem, at);
        if (in.error) throw std::runtime_error("the code at " + Hex(at) + " does not decode");
        if (!in.vex && in.map == 0 && in.opcode == 0xFF && (in.reg & 7) == 4 && in.Memory() && in.base < 0 && in.index >= 0 &&
            in.scale == static_cast<int>(kPointerSize)) {
            if (!bounded || in.index != indexReg)
                throw std::runtime_error("the table jump at " + Hex(at) + " does not come right after cmp and ja on its index");
            table = static_cast<std::uintptr_t>(in.disp);
            break;
        }
        if (in.ret || (in.jump && !in.conditional))
            throw std::runtime_error("the function at " + Hex(function) + " " + (in.ret ? "returns" : "jumps") +
                                     " before it switches through a table");
        const bool ja = in.conditional && ((in.map == 0 && in.opcode == 0x77) || (in.map == 1 && in.opcode == 0x87));
        bounded = compared && ja;
        compared = false;
        // cmp r32, imm: the last case the table jump allows.
        if (!in.vex && in.map == 0 && (in.opcode == 0x81 || in.opcode == 0x83) && (in.reg & 7) == 7 && in.mod == 3 && in.hasImm) {
            const std::optional<Insn>& w = writer[in.rm];
            const bool fromStack = w && !w->vex && w->map == 0 && w->opcode == 0x8B && w->Memory() && !w->ripRelative && w->index < 0 &&
                                   (w->base == kRsp || w->base == kRbp);
            const bool passed = !w && kPointerSize == 8 && in.rm == kRdx;
            if (!fromStack && !passed)
                throw std::runtime_error("the switch at " + Hex(at) + " compares a register that is not the number as it was passed");
            compared = true;
            indexReg = in.rm;
            cases = (in.opcode == 0x83 ? static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int8_t>(in.imm))) : in.imm) + 1;
        }
        const int copy = CopyOfRcx(in);
        for (int r = 0; r < 16; ++r)
            if (MayWrite(in, r)) {
                self &= ~(1u << r);
                writer[r] = in;
            }
        if (copy >= 0 && ((self >> kRcx) & 1)) self |= 1u << copy;
        at += in.len;
    }
    if (!table) throw std::runtime_error("the function at " + Hex(function) + " switches through no table in its first 32 instructions");
    if (index >= cases)
        throw std::runtime_error("the function at " + Hex(function) + " switches over " + std::to_string(cases) + " cases, so not case " +
                                 std::to_string(index));
    if (!self) throw std::runtime_error("the function at " + Hex(function) + " keeps this in no register up to its switch");
    std::uintptr_t word = 0;
    if (!mem.Get(table + static_cast<std::uintptr_t>(index) * kPointerSize, word)) throw std::runtime_error("the table at " + Hex(table) + " does not read");
    const std::optional<std::uintptr_t> entry = codeAt(word);
    if (!entry) throw std::runtime_error("case " + std::to_string(index) + " of the table at " + Hex(table) + " is not in the module's code");
    at = *entry;
    for (int n = 0; n < 8; ++n) {
        const Insn in = Decode(mem, at);
        if (in.error) throw std::runtime_error("the code at " + Hex(at) + " does not decode");
        if (ThisOperand(in, self)) {
            const bool x87 = !in.vex && in.map == 0 && in.opcode == 0xD9 && (in.reg & 7) == 0;
            if (!x87 && !LoadsFloat(in))
                throw std::runtime_error("case " + std::to_string(index) + " at " + Hex(at) + " reads this, but not as a float");
            return in.disp;
        }
        if (in.ret || in.jump || in.call)
            throw std::runtime_error("case " + std::to_string(index) + " at " + Hex(*entry) + " reads nothing through this");
        for (int r = 0; r < 16; ++r)
            if (MayWrite(in, r)) self &= ~(1u << r);
        at += in.len;
    }
    throw std::runtime_error("case " + std::to_string(index) + " at " + Hex(*entry) + " reads nothing through this in 8 instructions");
}

std::vector<std::int64_t> IndirectSlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function) {
    const Listing l = Read(mem, codeMap, function);
    RefuseTableJumps(l, function);
    std::vector<std::int64_t> out;
    // Registers holding a vtable: loaded by `mov r, [object]` with nothing written to them since.
    std::uint32_t vtables = 0;
    for (std::size_t i = 0; i < l.insn.size(); ++i) {
        const Insn& in = l.insn[i];
        if (i > 0 && l.labels.count(l.at[i])) vtables = 0;
        const bool through = !in.vex && in.map == 0 && in.opcode == 0xFF && ((in.reg & 7) == 2 || (in.reg & 7) == 4) &&
                             in.Memory() && !in.ripRelative && in.index < 0 && in.base >= 0 && ((vtables >> in.base) & 1);
        if (through && std::find(out.begin(), out.end(), in.disp) == out.end()) out.push_back(in.disp);
        const bool loadsVtable = !in.vex && in.map == 0 && in.opcode == 0x8B && in.word && in.Memory() && !in.ripRelative &&
                                 in.index < 0 && in.base >= 0 && in.disp == 0;
        for (int r = 0; r < 16; ++r)
            if (MayWrite(in, r)) vtables &= ~(1u << r);
        if (in.jump || in.ret) vtables = 0;
        if (loadsVtable) vtables |= 1u << in.reg;
    }
    return out;
}

namespace {

// Where a function stores the three floats at `this + member`, each 4-byte
// lane where it was: a RIP-relative store's address, or with `throughThis` a
// store through `this`'s offset. Each lane is stored from SSE or AVX lanes, or
// 32- and 64-bit general registers, it loaded from those floats in order, with
// no other store of the same kind overlapping it. Stores in what it calls are
// not read.
std::vector<std::int64_t> LaneCopies(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function, std::int64_t member,
                                     bool throughThis) {
    const Listing l = Read(mem, codeMap, function);
    RefuseTableJumps(l, function);
    const std::vector<std::uint32_t> mask = ThisMasks(l);
    constexpr std::int64_t kUnknown = LLONG_MIN;
    using Lanes = std::array<std::int64_t, 4>;
    const Lanes unknown{kUnknown, kUnknown, kUnknown, kUnknown};
    // What each vector register's four float lanes, and each general
    // register's two 32-bit halves, hold: the offset from this of the float
    // loaded into it, or kUnknown.
    std::array<Lanes, 16> xmm, gpr;
    xmm.fill(unknown);
    gpr.fill(unknown);
    struct Store {
        std::int64_t at;
        std::size_t size;
        std::int64_t from;  // the lane's offset from this, or kUnknown
    };
    std::vector<Store> stores;
    for (std::size_t i = 0; i < l.insn.size(); ++i) {
        const Insn& in = l.insn[i];
        if (i > 0 && l.labels.count(l.at[i])) {
            xmm.fill(unknown);
            gpr.fill(unknown);
        }
        const bool fromThis = ThisOperand(in, mask[i]);
        const auto lane = [&](int k) { return fromThis ? in.disp + 4 * k : kUnknown; };
        const bool sse = in.map == 1 && !in.vexL && in.modrm && in.reg < 16;
        const bool wide = (in.pp <= 1 && (in.opcode == 0x10 || in.opcode == 0x11 || in.opcode == 0x28 || in.opcode == 0x29)) ||
                          ((in.pp == 1 || in.pp == 2) && (in.opcode == 0x6F || in.opcode == 0x7F));
        // mov r32 or r64 to or from memory
        const bool gprMove = !in.vex && in.map == 0 && in.pp == 0 && in.Memory() && (in.opcode == 0x8B || in.opcode == 0x89);
        const bool movq = in.opcode == 0x7E && in.pp == 2, movd = in.opcode == 0x6E && in.pp == 1;
        if (sse && in.Memory() && (in.opcode == 0x10 || in.opcode == 0x28 || in.opcode == 0x6F || movq || movd)) {
            // movss, movsd, movups/movaps/movdqu, movq and movd loads
            if ((in.opcode == 0x10 && in.pp == 2) || (movd && !in.rexW)) xmm[in.reg] = {lane(0), kUnknown, kUnknown, kUnknown};
            else if ((in.opcode == 0x10 && in.pp == 3) || movq || movd) xmm[in.reg] = {lane(0), lane(1), kUnknown, kUnknown};
            else if (wide) xmm[in.reg] = {lane(0), lane(1), lane(2), lane(3)};
            else xmm[in.reg] = unknown;
            continue;
        }
        if (gprMove && in.opcode == 0x8B) {
            gpr[in.reg] = {lane(0), in.rexW ? lane(1) : kUnknown, kUnknown, kUnknown};
            continue;
        }
        if (in.vex && in.map == 3 && in.opcode == 0x21 && in.pp == 1 && in.hasImm && !in.vexL) {
            // vinsertps: the other source's lanes, one replaced, any zeroed
            Lanes d = xmm[in.vvvv];
            const int to = static_cast<int>((in.imm >> 4) & 3);
            d[to] = in.Memory() ? lane(0) : xmm[in.rm][(in.imm >> 6) & 3];
            for (int z = 0; z < 4; ++z)
                if ((in.imm >> z) & 1) d[z] = kUnknown;
            xmm[in.reg] = d;
            continue;
        }
        const bool counted = throughThis ? fromThis : in.Memory() && in.ripRelative;
        if (counted && MayStore(in)) {
            // Each lane stored, as the float it holds; a store of any other
            // kind covers what it may write with nothing known.
            const std::int64_t to = throughThis ? in.disp : static_cast<std::int64_t>(in.ripTarget);
            const auto put = [&](const Lanes& from, int count, int first) {
                for (int k = 0; k < count; ++k) stores.push_back({to + 4 * k, 4, from[first + k]});
            };
            const Lanes& vec = xmm[in.reg & 15];
            if (gprMove) {
                put(gpr[in.reg & 15], in.rexW ? 2 : 1, 0);
                continue;
            }
            if (sse && in.opcode == 0x11 && in.pp == 2) {
                put(vec, 1, 0);
                continue;
            }
            if (sse && in.opcode == 0x11 && in.pp == 3) {
                put(vec, 2, 0);
                continue;
            }
            if (sse && wide) {
                put(vec, 4, 0);
                continue;
            }
            if (sse && in.opcode == 0xD6 && in.pp == 1) {
                put(vec, 2, 0);
                continue;
            }
            if (sse && in.opcode == 0x7E && in.pp == 1) {
                put(vec, in.rexW ? 2 : 1, 0);
                continue;
            }
            if (in.vex && in.map == 3 && in.opcode == 0x17 && in.pp == 1 && in.hasImm) {
                put(vec, 1, static_cast<int>(in.imm & 3));
                continue;
            }
            stores.push_back({to, StoreSize(in), kUnknown});
        }
        if (in.call || in.jump || in.ret) {
            xmm.fill(unknown);
            gpr.fill(unknown);
            continue;
        }
        for (int r = 0; r < 16; ++r)
            if (MayWrite(in, r)) gpr[r] = unknown;
        if (in.map >= 1 && in.modrm) {
            // Any other vector instruction may write the registers it names.
            xmm[in.reg & 15] = unknown;
            if (in.mod == 3) xmm[in.rm & 15] = unknown;
            if (in.vvvv >= 0) xmm[in.vvvv] = unknown;
        } else if (in.map >= 1) {
            xmm.fill(unknown);
        }
    }
    std::vector<std::int64_t> out;
    for (const Store& s : stores) {
        if (s.from != member || s.size != 4) continue;
        bool copy = true;
        for (std::int64_t c = 0; c < 3 && copy; ++c) {
            const std::int64_t lo = s.at + 4 * c, hi = lo + 4;
            int overlapping = 0;
            bool exact = false;
            for (const Store& o : stores) {
                if (!(o.at < hi && lo < o.at + static_cast<std::int64_t>(o.size))) continue;
                ++overlapping;
                exact = o.at == lo && o.size == 4 && o.from == member + 4 * c;
            }
            copy = overlapping == 1 && exact;
        }
        if (copy && std::find(out.begin(), out.end(), s.at) == out.end()) out.push_back(s.at);
    }
    return out;
}

}  // namespace

std::vector<std::uintptr_t> CopyTargets(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function,
                                        std::int64_t member) {
    std::vector<std::uintptr_t> out;
    for (const std::int64_t at : LaneCopies(mem, codeMap, function, member, false)) out.push_back(static_cast<std::uintptr_t>(at));
    return out;
}

std::vector<std::int64_t> MemberCopies(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function, std::int64_t member) {
    return LaneCopies(mem, codeMap, function, member, true);
}

std::uintptr_t ClassVtable(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass, std::int64_t offset) {
    const std::uintptr_t locator = HeaderBase(mem, map.base) + Locator(mem, map, klass, offset);
    std::vector<std::uintptr_t> found;
    for (const cameraunlock::memory::Range& r : map.readonly) {
        const std::vector<char> bytes = ReadRange(mem, r);
        for (std::size_t i = (kPointerSize - (r.begin - map.base) % kPointerSize) % kPointerSize; i + kPointerSize <= bytes.size();
             i += kPointerSize) {
            std::uintptr_t v;
            std::memcpy(&v, bytes.data() + i, kPointerSize);
            if (v == locator && PointerWords(mem, map).At(r.begin + i)) found.push_back(r.begin + i + kPointerSize);
        }
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " vtables of class " + klass + " point at its RTTI; this needs one");
    return found.front();
}

std::optional<std::uintptr_t> AdjustorTarget(const cameraunlock::memory::Memory& mem, std::uintptr_t at, std::int64_t adjust) {
    const Insn in = Decode(mem, at);
    if (in.error || in.vex || in.map != 0 || !in.word || !in.modrm) return std::nullopt;
    const auto imm = [&] { return in.opcode == 0x83 ? static_cast<std::int8_t>(in.imm) : static_cast<std::int32_t>(in.imm); };
    const bool arithmetic = (in.opcode == 0x81 || in.opcode == 0x83) && in.mod == 3 && in.rm == kRcx;
    const bool sub = arithmetic && (in.reg & 7) == 5 && imm() == adjust;
    const bool add = arithmetic && (in.reg & 7) == 0 && imm() == -adjust;
    const bool lea = in.opcode == 0x8D && in.reg == kRcx && in.Memory() && !in.ripRelative && in.base == kRcx && in.index < 0 &&
                     in.disp == -adjust;
    if (!sub && !add && !lea) return std::nullopt;
    const Insn jump = Decode(mem, at + in.len);
    if (jump.error || !jump.jump || jump.conditional || !jump.branchTarget) return std::nullopt;
    return jump.branchTarget;
}

std::size_t VtableCount(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass) {
    return Locators(mem, map, klass).size();
}

std::uintptr_t HeaderBase(const cameraunlock::memory::Memory& mem, std::uintptr_t base) {
    if constexpr (kPointerSize == 4) {
        (void)mem;
        return base;
    } else {
        // OptionalHeader.ImageBase, 24 bytes into a PE32+ optional header.
        return mem.Ptr(base + mem.Or0<std::uint32_t>(base + 0x3C) + 0x30);
    }
}

namespace {

// A 32-bit module's base relocations, read whole; nothing when it has none.
[[maybe_unused]] std::optional<std::vector<std::uint8_t>> Relocations(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS nt{};
    if (!mem.Get(map.base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || !mem.Get(map.base + dos.e_lfanew, nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
        throw std::runtime_error("the module has no 32-bit PE headers at its base");
    if (nt.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_BASERELOC) return std::nullopt;
    const IMAGE_DATA_DIRECTORY dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (!dir.VirtualAddress || !dir.Size) return std::nullopt;
    if (static_cast<std::uint64_t>(dir.VirtualAddress) + dir.Size > map.end - map.base)
        throw std::runtime_error("the module's base relocations at +" + Hex(dir.VirtualAddress) + " run past its image");
    std::vector<std::uint8_t> bytes(dir.Size);
    if (!mem.Read(map.base + dir.VirtualAddress, bytes.data(), bytes.size()))
        throw std::runtime_error("the module's base relocations do not read");
    return bytes;
}

// Each address of the module a relocation covers, handed to `each`. One block for each 4 KB page with pointers in it: a page address, the
// block's size, then a 16-bit entry for each pointer, its type in the top four
// bits and its offset in the page in the rest. A block of size 0 ends them
// where the directory's size runs on into padding.
template <class F>
void EachRelocated(const std::vector<std::uint8_t>& bytes, std::uintptr_t base, F&& each) {
    for (std::size_t block = 0; block + sizeof(IMAGE_BASE_RELOCATION) <= bytes.size();) {
        IMAGE_BASE_RELOCATION head;
        std::memcpy(&head, bytes.data() + block, sizeof head);
        if (head.SizeOfBlock == 0) return;
        if (head.SizeOfBlock < sizeof head || head.SizeOfBlock > bytes.size() - block)
            throw std::runtime_error("a block of the module's base relocations at +" + Hex(block) + " has a size of " +
                                     std::to_string(head.SizeOfBlock));
        for (std::size_t k = block + sizeof head; k + 2 <= block + head.SizeOfBlock; k += 2) {
            std::uint16_t e;
            std::memcpy(&e, bytes.data() + k, 2);
            if (e >> 12 == IMAGE_REL_BASED_HIGHLOW) each(base + head.VirtualAddress + (e & 0xFFFu));
        }
        block += head.SizeOfBlock;
    }
}

}  // namespace

PointerWords::PointerWords(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    if constexpr (kPointerSize == 8) {
        (void)mem;
        (void)map;
    } else {
        const std::optional<std::vector<std::uint8_t>> bytes = Relocations(mem, map);
        if (!bytes) return;
        any_ = false;
        EachRelocated(*bytes, map.base, [&](std::uintptr_t site) { sites_.push_back(site); });
        std::sort(sites_.begin(), sites_.end());
    }
}

std::vector<std::uintptr_t> VtableEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable) {
    const std::uintptr_t headerBase = HeaderBase(mem, map.base);
    std::vector<std::uintptr_t> out;
    for (std::uintptr_t at = vtable;; at += kPointerSize) {
        std::uintptr_t v = 0;
        if (!mem.Get(at, v) || v < headerBase) break;
        const std::uintptr_t entry = static_cast<std::uintptr_t>(v - headerBase) + map.base;
        if (!map.InCode(entry)) break;
        out.push_back(entry);
    }
    return out;
}

std::set<std::uintptr_t> ImportSlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name) {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS nt{};
    if (!mem.Get(map.base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || !mem.Get(map.base + dos.e_lfanew, nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
        throw std::runtime_error(kPointerSize == 8 ? "the module has no 64-bit PE headers at its base"
                                                   : "the module has no 32-bit PE headers at its base");
    const IMAGE_DATA_DIRECTORY dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) throw std::runtime_error("the module imports nothing, so not " + name);
    // The import address table: where the loader writes each function's address.
    std::set<std::uintptr_t> slots;
    for (std::uintptr_t at = map.base + dir.VirtualAddress;; at += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
        IMAGE_IMPORT_DESCRIPTOR d{};
        if (!mem.Get(at, d)) throw std::runtime_error("the module's import directory does not read");
        if (!d.Name) break;
        // The names are read from the lookup table, which the loader leaves as
        // it is; the address table holds them only until the loader binds it.
        if (!d.OriginalFirstThunk || !d.FirstThunk)
            throw std::runtime_error("an import descriptor of the module has no lookup table to read its names from");
        for (std::uintptr_t k = 0;; ++k) {
            std::uintptr_t entry = 0;
            if (!mem.Get(map.base + d.OriginalFirstThunk + kPointerSize * k, entry))
                throw std::runtime_error("the module's import lookup table does not read");
            if (!entry) break;
            if (entry & IMAGE_ORDINAL_FLAG) continue;
            // IMAGE_IMPORT_BY_NAME: a two-byte hint, then the name.
            if (mem.Ascii(map.base + static_cast<std::uint32_t>(entry) + 2, 4096) == name)
                slots.insert(map.base + d.FirstThunk + kPointerSize * k);
        }
    }
    if (slots.empty()) throw std::runtime_error("the module imports no function named " + name);
    return slots;
}

std::vector<std::uintptr_t> ImportThunks(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name) {
    const std::set<std::uintptr_t> slots = ImportSlots(mem, map, name);
    std::vector<std::uintptr_t> out;
    for (const cameraunlock::memory::Range& r : map.code) {
        const std::vector<char> bytes = ReadRange(mem, r);
        for (std::size_t i = 0; i + 6 <= bytes.size(); ++i) {
            if (static_cast<std::uint8_t>(bytes[i]) != 0xFF || static_cast<std::uint8_t>(bytes[i + 1]) != 0x25) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, bytes.data() + i + 2, 4);
            // jmp [rip + rel] on x64, jmp [address] on x86.
            const std::uintptr_t to = kPointerSize == 8 ? r.begin + i + 6 + static_cast<std::intptr_t>(rel)
                                                        : static_cast<std::uint32_t>(rel) - HeaderBase(mem, map.base) + map.base;
            if (slots.count(to)) out.push_back(r.begin + i);
        }
    }
    return out;
}

std::int64_t BaseOffset(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass, const std::string& base) {
    const auto at = [&](std::uintptr_t field) { return map.base + RttiRva(mem, map.base, mem.Or0<std::uint32_t>(field)); };
    const std::uintptr_t col = map.base + Locator(mem, map, klass);
    const std::uintptr_t hierarchy = at(col + 16);
    const std::uint32_t count = mem.Or0<std::uint32_t>(hierarchy + 8);
    const std::uintptr_t array = at(hierarchy + 12);
    const std::string asClass = TypeName(base, 'V'), asStruct = TypeName(base, 'U');
    std::vector<std::pair<std::int32_t, std::int32_t>> found;  // mdisp, pdisp
    for (std::uint32_t k = 1; k < count && k < 1024; ++k) {
        const std::uintptr_t descriptor = at(array + 4 * k);
        const std::string name = mem.Ascii(at(descriptor) + kTypeName, 512);
        if (name == asClass || name == asStruct)
            found.push_back({mem.Or0<std::int32_t>(descriptor + 8), mem.Or0<std::int32_t>(descriptor + 12)});
    }
    if (found.size() != 1)
        throw std::runtime_error("RTTI lists " + base + " among the bases of " + klass + " " + std::to_string(found.size()) +
                                 " times; this needs once");
    if (found.front().second != -1) throw std::runtime_error(klass + " holds " + base + " as a virtual base");
    return found.front().first;
}

}  // namespace uht::exported::code
