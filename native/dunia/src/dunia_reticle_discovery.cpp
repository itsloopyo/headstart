// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_reticle_discovery.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <set>

#include "dunia_code_x64.h"

namespace uht::dunia::reticle {
namespace {

using code::Call;
using code::CallTarget;
using code::Decode;
using code::Follow;
using code::Instruction;
using code::MovReg;
using code::Reg;
using code::Rm;

// How far back from the publish's lea the threshold test starts (0x13 in both
// Far Cry 6 builds), and how far into the update its first call is.
constexpr std::size_t kBack = 0x30;
constexpr std::size_t kPrologue = 0x80;

// `[base+disp32]` with no SIB byte and no rip: the base and the displacement.
std::optional<std::pair<unsigned, std::int64_t>> BaseDisp(const hde64s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3 || (hs.flags & F_SIB) || (hs.modrm_mod == 0 && hs.modrm_rm == 5))
        return std::nullopt;
    std::int64_t disp = 0;
    if (hs.flags & F_DISP8) disp = static_cast<std::int8_t>(hs.disp.disp8);
    if (hs.flags & F_DISP32) disp = static_cast<std::int32_t>(hs.disp.disp32);
    return std::pair{Rm(hs), disp};
}

// A stack or frame slot: `[base+disp]` as BaseDisp reads it, or `[rsp+disp]`,
// which needs a SIB byte with no index.
std::optional<std::pair<unsigned, std::int64_t>> Slot(const hde64s& hs) {
    if (const auto at = BaseDisp(hs)) return at;
    if (!(hs.flags & F_MODRM) || !(hs.flags & F_SIB) || hs.modrm_mod == 0 || hs.modrm_mod == 3) return std::nullopt;
    if (hs.sib_base != 4 || hs.rex_b || hs.sib_index != 4 || hs.rex_x) return std::nullopt;
    std::int64_t disp = 0;
    if (hs.flags & F_DISP8) disp = static_cast<std::int8_t>(hs.disp.disp8);
    if (hs.flags & F_DISP32) disp = static_cast<std::int32_t>(hs.disp.disp32);
    return std::pair{4u, disp};
}

// An SSE instruction `opcode2 xmmA, ...` with or without the F3 prefix.
bool Sse(const hde64s& hs, std::uint8_t opcode2, bool f3, unsigned xmm) {
    return hs.opcode == 0x0F && hs.opcode2 == opcode2 && ((hs.flags & F_PREFIX_REPX) != 0) == f3 && !(hs.flags & F_PREFIX_66) &&
           Reg(hs) == xmm;
}

// The threshold test that guards the publish: the y half of the float2 at
// [pointer] against its old value, ending in the jbe at `jbe`:
//   movss xmmA, [pointer+4]; subss xmmA, ..; andps xmmA, ..; comiss xmmA, ..
bool ThresholdTest(const cameraunlock::memory::Memory& mem, std::uintptr_t jbe, unsigned pointer) {
    // Decoding from a byte that is not an instruction start can still land on
    // the jbe, so every window that does is tried.
    for (std::size_t back = kBack; back >= 4; --back) {
        const std::vector<Instruction> run = Decode(mem, jbe - back, back);
        if (run.size() < 4 || run.back().at + run.back().hs.len != jbe) continue;
        const hde64s& load = run[run.size() - 4].hs;
        const unsigned x = Reg(load);
        const auto from = BaseDisp(load);
        if (Sse(load, 0x10, true, x) && from && *from == std::pair<unsigned, std::int64_t>{pointer, 4} &&
            Sse(run[run.size() - 3].hs, 0x5C, true, x) && Sse(run[run.size() - 2].hs, 0x54, false, x) &&
            Sse(run.back().hs, 0x2F, false, x))
            return true;
    }
    return false;
}

// Whether the function at `root` keeps its first argument in `reg` before its
// first call.
bool KeepsFirstArgument(const cameraunlock::memory::Memory& mem, std::uintptr_t root, unsigned reg) {
    for (const Instruction& i : Decode(mem, root, kPrologue)) {
        if (Call(i) || i.hs.opcode == 0xC3) return false;
        if (MovReg(i.hs, reg, 1)) return true;
    }
    return false;
}

// The displacements `lea pointer, [weapon+d]` loads in the function at `root`.
std::set<std::uint32_t> PointerOffsets(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root, unsigned pointer, unsigned weapon) {
    std::set<std::uint32_t> out;
    for (const cameraunlock::memory::Range& r : code.Parts(root))
        for (const Instruction& i : Decode(mem, r.begin, r.end - r.begin))
            if (i.hs.opcode == 0x8D && i.hs.rex_w && Reg(i.hs) == pointer)
                if (const auto p = BaseDisp(i.hs); p && p->first == weapon && p->second > 0) out.insert(static_cast<std::uint32_t>(p->second));
    return out;
}

// One publish read at `lea` (`lea rcx, [weapon+property]`), or nothing.
std::optional<Site> ReadSite(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t lea) {
    const std::vector<Instruction> run = Decode(mem, lea, 0x20);
    if (run.size() < 3) return std::nullopt;
    const hde64s& l = run[0].hs;
    const auto property = BaseDisp(l);
    if (l.opcode != 0x8D || !l.rex_w || Reg(l) != 1 || !property || property->second <= 0 || !(l.flags & F_DISP32)) return std::nullopt;
    const hde64s& m = run[1].hs;
    if (m.opcode != 0x8B || !MovReg(m, 2, Rm(m)) || !Call(run[2])) return std::nullopt;
    const unsigned weapon = property->first, pointer = Rm(m);
    if (weapon == pointer || weapon == 4 || pointer == 4) return std::nullopt;
    // The jbe just before: a short one is two bytes, a near one six. A byte
    // of a near jbe's offset can read as a short one, so both are tried.
    std::array<std::uint8_t, 6> j{};
    if (!mem.Read(lea - 6, j.data(), j.size())) return std::nullopt;
    const bool shortJbe = j[4] == 0x76 && ThresholdTest(mem, lea - 2, pointer);
    const bool nearJbe = !shortJbe && j[0] == 0x0F && j[1] == 0x86 && ThresholdTest(mem, lea - 6, pointer);
    if (!shortJbe && !nearJbe) return std::nullopt;
    const std::uintptr_t root = code.RootOf(lea);
    if (!root || !KeepsFirstArgument(mem, root, weapon)) return std::nullopt;
    const std::set<std::uint32_t> offsets = PointerOffsets(mem, code, root, pointer, weapon);
    if (offsets.size() != 1) return std::nullopt;
    Site s;
    s.update = root;
    s.publish = Follow(mem, CallTarget(run[2]));
    s.position = *offsets.begin();
    s.property = static_cast<std::uint32_t>(property->second);
    return s;
}

// `movss xmmA, [base+disp]` (F3 0F 10), or nothing.
std::optional<std::pair<unsigned, std::pair<unsigned, std::int64_t>>> MovssLoad(const hde64s& hs) {
    if (!Sse(hs, 0x10, true, Reg(hs))) return std::nullopt;
    const auto at = BaseDisp(hs);
    if (!at) return std::nullopt;
    return std::pair{Reg(hs), *at};
}

// The publish of a copy, read at `lea` (`lea rcx, [weapon+property]`), in Far
// Cry 5's and New Dawn's shape: the update hands the HUD its place on every
// call, through a copy of the float2 on the stack:
//   movss xmmA, [rW+position]; lea rcx, [rW+property]; movss xmmB, [rW+position+4];
//   lea rdx, [rS+d]; movss [rS+d], xmmA; movss [rS+d+4], xmmB; call publish
// The four after the lea may come in any order, so long as y is loaded before
// it is stored; rS is rsp or rbp.
std::optional<Site> ReadCopySite(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t lea) {
    // The lea alone first: most sites read are not one.
    const std::vector<Instruction> head = Decode(mem, lea, 7);
    if (head.empty()) return std::nullopt;
    const hde64s& l = head[0].hs;
    const auto property = BaseDisp(l);
    if (l.opcode != 0x8D || !l.rex_w || Reg(l) != 1 || !property || property->second <= 0 || !(l.flags & F_DISP32)) return std::nullopt;
    const std::vector<Instruction> run = Decode(mem, lea, 0x40);
    if (run.size() < 6 || !Call(run[5])) return std::nullopt;
    const unsigned weapon = property->first;
    if (weapon == 4) return std::nullopt;
    // The x half's load ends at the lea: 8 bytes, 9 with a REX prefix.
    std::optional<std::pair<unsigned, std::pair<unsigned, std::int64_t>>> x;
    for (std::size_t back = 8; back <= 9 && !x; ++back) {
        const std::vector<Instruction> one = Decode(mem, lea - back, back);
        if (one.size() == 1 && one[0].at + one[0].hs.len == lea) x = MovssLoad(one[0].hs);
    }
    if (!x || x->second.first != weapon || x->second.second <= 0) return std::nullopt;
    const unsigned xa = x->first;
    const std::int64_t position = x->second.second;
    const auto frame = [](const std::optional<std::pair<unsigned, std::int64_t>>& at) { return at && (at->first == 4 || at->first == 5); };
    std::optional<unsigned> xb;
    std::size_t yLoaded = 0;
    std::optional<std::pair<unsigned, std::int64_t>> copy;
    struct Store {
        unsigned reg;
        std::pair<unsigned, std::int64_t> at;
        std::size_t k;
    };
    std::vector<Store> stores;
    for (std::size_t k = 1; k < 5; ++k) {
        const hde64s& hs = run[k].hs;
        if (const auto load = MovssLoad(hs); load && load->second == std::pair<unsigned, std::int64_t>{weapon, position + 4} && !xb) {
            xb = load->first;
            yLoaded = k;
        } else if (hs.opcode == 0x8D && hs.rex_w && Reg(hs) == 2 && frame(Slot(hs)) && !copy) {
            copy = Slot(hs);
        } else if (Sse(hs, 0x11, true, Reg(hs)) && frame(Slot(hs)) && stores.size() < 2) {
            stores.push_back({Reg(hs), *Slot(hs), k});
        } else {
            return std::nullopt;
        }
    }
    if (!xb || *xb == xa || !copy || copy->first == weapon || stores.size() != 2) return std::nullopt;
    // Whichever store came first, one puts x at the copy and the other y,
    // already loaded, after it.
    const auto stored = [&](unsigned reg, std::int64_t d, std::size_t after) {
        for (const Store& st : stores)
            if (st.reg == reg && st.at == std::pair<unsigned, std::int64_t>{copy->first, copy->second + d} && st.k > after) return true;
        return false;
    };
    if (!stored(xa, 0, 0) || !stored(*xb, 4, yLoaded)) return std::nullopt;
    const std::uintptr_t root = code.RootOf(lea);
    if (!root || !KeepsFirstArgument(mem, root, weapon)) return std::nullopt;
    Site s;
    s.update = root;
    s.publish = Follow(mem, CallTarget(run[5]));
    s.position = static_cast<std::uint32_t>(position);
    s.property = static_cast<std::uint32_t>(property->second);
    s.insidePublish = true;
    return s;
}

// `[rip+disp32]`: the address read, or nothing.
std::optional<std::uintptr_t> RipAt(const Instruction& i) {
    const hde64s& hs = i.hs;
    if (!(hs.flags & F_MODRM) || hs.modrm_mod != 0 || hs.modrm_rm != 5) return std::nullopt;
    return static_cast<std::uintptr_t>(static_cast<std::int64_t>(i.at) + hs.len + static_cast<std::int32_t>(hs.disp.disp32));
}

bool WritesGpr(const hde64s& hs, unsigned reg);

// How far rbp sits above rsp once the prologue of the function at `root` has
// run (pushes, `lea rbp, [rsp+k]` or `mov rbp, rsp`, `sub rsp, n`, in any
// order before its first call); nothing for a function with no rbp frame, or
// one whose frame size is not an immediate (a call before the `sub rsp`, as
// with __chkstk, `sub rsp, rax`, `and rsp, -n`, any other write to rsp or rbp).
std::optional<std::int64_t> FrameBase(const cameraunlock::memory::Memory& mem, std::uintptr_t root) {
    std::int64_t rsp = 0;
    std::optional<std::int64_t> rbp;
    bool subbed = false;
    for (const Instruction& i : Decode(mem, root, kPrologue)) {
        const hde64s& hs = i.hs;
        if (Call(i)) {
            if (!subbed) return std::nullopt;
            break;
        }
        if (hs.opcode == 0xC3) break;
        const bool subRsp =
            hs.rex_w && (hs.opcode == 0x83 || hs.opcode == 0x81) && hs.modrm_mod == 3 && hs.modrm_reg == 5 && Rm(hs) == 4;
        if (hs.opcode >= 0x50 && hs.opcode <= 0x57 && !(hs.flags & F_MODRM)) {
            rsp -= 8;
        } else if (hs.opcode == 0x8D && hs.rex_w && Reg(hs) == 5) {
            const auto s = Slot(hs);
            if (!s || s->first != 4) return std::nullopt;
            rbp = rsp + s->second;
        } else if (MovReg(hs, 5, 4)) {
            rbp = rsp;
        } else if (subRsp) {
            rsp -= hs.opcode == 0x83 ? static_cast<std::int8_t>(hs.imm.imm8) : static_cast<std::int32_t>(hs.imm.imm32);
            subbed = true;
        } else if (WritesGpr(hs, 4) || WritesGpr(hs, 5)) {
            return std::nullopt;
        }
    }
    if (!rbp) return std::nullopt;
    return *rbp - rsp;
}

// Every instruction of every part of the function at `root`.
std::vector<Instruction> DecodeFunction(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t root) {
    std::vector<Instruction> out;
    for (const cameraunlock::memory::Range& r : code.Parts(root)) {
        std::vector<Instruction> part = Decode(mem, r.begin, r.end - r.begin);
        out.insert(out.end(), part.begin(), part.end());
    }
    // In address order, whatever order the parts are listed in.
    std::sort(out.begin(), out.end(), [](const Instruction& a, const Instruction& b) { return a.at < b.at; });
    return out;
}

// Whether every load into `xmm` from a constant in the function is -0.0f, the
// sign bit alone (what `xorps` with it does is negate), and there is one.
// Loads from the stack (a saved register put back) are not read.
bool SignMask(const cameraunlock::memory::Memory& mem, const std::vector<Instruction>& function, unsigned xmm) {
    int loads = 0;
    for (const Instruction& i : function) {
        const hde64s& hs = i.hs;
        // movss (F3 0F 10) or movaps / movups (0F 28 / 0F 10) into xmm from [rip+d].
        const bool load = hs.opcode == 0x0F && (hs.opcode2 == 0x10 || hs.opcode2 == 0x28) && !(hs.flags & F_PREFIX_66) && Reg(hs) == xmm;
        // A register restored from the stack on the way out is not a constant.
        const auto at = load ? RipAt(i) : std::nullopt;
        if (!at) continue;
        std::uint32_t v = 0;
        if (!mem.Read(*at, &v, sizeof(v)) || v != 0x80000000u) return false;
        ++loads;
    }
    return loads > 0;
}

// Whether `hs` writes general register `reg` (x86 numbering): the common
// forms with a register destination, pops, mov reg, imm, and a call for the
// registers a call does not keep (rax, rcx, rdx, r8 to r11).
bool WritesGpr(const hde64s& hs, unsigned reg) {
    if (hs.opcode == 0xE8 || (hs.opcode == 0xFF && (hs.flags & F_MODRM) && hs.modrm_reg == 2))
        return reg <= 2 || (reg >= 8 && reg <= 11);
    if (hs.opcode >= 0xB8 && hs.opcode <= 0xBF) return ((hs.opcode & 7u) | (hs.rex_b << 3)) == reg;
    // mov r8, imm8 (with a rex, spl to dil and r8b up; without, al to bh)
    if (hs.opcode >= 0xB0 && hs.opcode <= 0xB7) {
        const unsigned r = (hs.opcode & 7u) | (hs.rex_b << 3);
        return (hs.flags & F_PREFIX_REX) || r < 4 ? r == reg : r - 4 == reg;
    }
    // xchg rax, r; cdq / cqo (rdx)
    if ((hs.opcode >= 0x91 && hs.opcode <= 0x97) || (hs.opcode == 0x90 && hs.rex_b)) return reg == 0 || ((hs.opcode & 7u) | (hs.rex_b << 3)) == reg;
    if (hs.opcode == 0x99) return reg == 2;
    if (hs.opcode == 0x0F && hs.opcode2 >= 0xC8 && hs.opcode2 <= 0xCF) return ((hs.opcode2 & 7u) | (hs.rex_b << 3)) == reg;
    // String instructions write rcx (counted down by rep), rsi and rdi as each
    // moves them, and lods rax. A8 and A9 among them are test al/eax, imm,
    // which write nothing. cpuid writes rax to rdx, rdtsc rax and rdx.
    if (hs.opcode >= 0xA4 && hs.opcode <= 0xA7) return reg == 1 || reg == 6 || reg == 7;  // movs, cmps
    if (hs.opcode == 0xAA || hs.opcode == 0xAB || hs.opcode == 0xAE || hs.opcode == 0xAF) return reg == 1 || reg == 7;  // stos, scas
    if (hs.opcode == 0xAC || hs.opcode == 0xAD) return reg <= 1 || reg == 6;  // lods
    if (hs.opcode == 0x0F && (hs.opcode2 == 0xA2 || hs.opcode2 == 0x31)) return reg <= 3;
    if (hs.opcode >= 0x58 && hs.opcode <= 0x5F && !(hs.flags & F_MODRM)) return ((hs.opcode & 7u) | (hs.rex_b << 3)) == reg;
    // add / or / adc / sbb / and / sub / xor on al, eax or rax with an
    // immediate (04 05 0C 0D ... 34 35; 3C 3D are cmp); mov al / eax / rax,
    // moffs; cbw / cwde / cdqe, lahf, xlat.
    if (!(hs.flags & F_MODRM) && hs.opcode <= 0x35 && ((hs.opcode & 7u) == 4 || (hs.opcode & 7u) == 5)) return reg == 0;
    if (hs.opcode == 0xA0 || hs.opcode == 0xA1 || hs.opcode == 0x98 || hs.opcode == 0x9F || hs.opcode == 0xD7) return reg == 0;
    if (hs.opcode >= 0xE0 && hs.opcode <= 0xE2) return reg == 1;  // loop; jrcxz (E3) only reads it
    if (hs.opcode == 0xC9 || hs.opcode == 0xC8) return reg == 4 || reg == 5;  // leave, enter
    if (!(hs.flags & F_MODRM)) return false;
    switch (hs.opcode) {
        case 0x8B: case 0x8D: case 0x63: case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33:
        case 0x69: case 0x6B: case 0x8A: case 0x02: case 0x0A: case 0x12: case 0x1A: case 0x22: case 0x2A: case 0x32:
            return Reg(hs) == reg;
        case 0x87: case 0x86:
            return Reg(hs) == reg || (hs.modrm_mod == 3 && Rm(hs) == reg);
        case 0x88: case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x28: case 0x30: case 0xC6: case 0xC0:
        case 0xD0: case 0xD2: case 0x80: case 0xF6: case 0xFE:
            if (hs.opcode == 0x80 && hs.modrm_reg == 7) return false;
            if (hs.opcode == 0xF6) return (hs.modrm_mod == 3 && (hs.modrm_reg == 2 || hs.modrm_reg == 3) && Rm(hs) == reg) ||
                                          (hs.modrm_reg >= 4 && reg == 0);
            if (hs.modrm_mod != 3) return false;
            return (hs.flags & F_PREFIX_REX) || Rm(hs) < 4 ? Rm(hs) == reg : Rm(hs) - 4 == reg;
        case 0x89: case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31: case 0xC7: case 0xC1:
        case 0xD1: case 0xD3:
            return hs.modrm_mod == 3 && Rm(hs) == reg;
        case 0x81: case 0x83:
            return hs.modrm_mod == 3 && hs.modrm_reg != 7 && Rm(hs) == reg;
        case 0xF7:
            return (hs.modrm_mod == 3 && (hs.modrm_reg == 2 || hs.modrm_reg == 3) && Rm(hs) == reg) ||
                   (hs.modrm_reg >= 4 && (reg == 0 || reg == 2));
        case 0xFF:
            return hs.modrm_mod == 3 && hs.modrm_reg <= 1 && Rm(hs) == reg;
        case 0x8F: case 0x8C:  // pop r/m, mov r/m, sreg
            return hs.modrm_mod == 3 && Rm(hs) == reg;
        case 0x0F:
            // shld / shrd, bts / btr / btc (and the 0F BA immediate forms
            // /5 to /7), rdrand / rdseed: the r/m operand.
            if (hs.opcode2 == 0xA4 || hs.opcode2 == 0xA5 || hs.opcode2 == 0xAC || hs.opcode2 == 0xAD || hs.opcode2 == 0xAB ||
                hs.opcode2 == 0xB3 || hs.opcode2 == 0xBB || (hs.opcode2 == 0xBA && hs.modrm_reg >= 5))
                return hs.modrm_mod == 3 && Rm(hs) == reg;
            if (hs.opcode2 == 0xC7) return hs.modrm_mod == 3 ? Rm(hs) == reg : (reg == 0 || reg == 2);
            if (hs.opcode2 == 0xB6 || hs.opcode2 == 0xB7 || hs.opcode2 == 0xBE || hs.opcode2 == 0xBF || hs.opcode2 == 0xAF ||
                (hs.opcode2 >= 0x40 && hs.opcode2 <= 0x4F) || hs.opcode2 == 0x2C || hs.opcode2 == 0x2D || hs.opcode2 == 0xBC ||
                hs.opcode2 == 0xBD || hs.opcode2 == 0xB8 || hs.opcode2 == 0xC0 || hs.opcode2 == 0xC1 || hs.opcode2 == 0xB0 ||
                hs.opcode2 == 0xB1 || hs.opcode2 == 0x50 || hs.opcode2 == 0xD7 || hs.opcode2 == 0xC5)
                return Reg(hs) == reg || ((hs.opcode2 == 0xB0 || hs.opcode2 == 0xB1) && reg == 0) ||
                       ((hs.opcode2 == 0xC0 || hs.opcode2 == 0xC1) && hs.modrm_mod == 3 && Rm(hs) == reg);
            // setcc r8
            if (hs.opcode2 >= 0x90 && hs.opcode2 <= 0x9F)
                return hs.modrm_mod == 3 && ((hs.flags & F_PREFIX_REX) || Rm(hs) < 4 ? Rm(hs) == reg : Rm(hs) - 4 == reg);
            // movd / movq r/m, xmm or mm (F3 0F 7E is movq into an xmm)
            if (hs.opcode2 == 0x7E && !(hs.flags & F_PREFIX_REPX)) return hs.modrm_mod == 3 && Rm(hs) == reg;
            return false;
        default:
            return false;
    }
}

bool StoresToMemory(const hde64s& hs);

// How many bytes `hs` writes at its memory operand, 0 for none, for the
// forms a compiler fills a stack slot with that ReadEventSite does not read
// itself.
std::size_t StoreWidth(const hde64s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3) return 0;
    const bool byteForm = hs.opcode == 0x88 || hs.opcode == 0xC6 || hs.opcode == 0x86 || hs.opcode == 0x80 || hs.opcode == 0xF6 ||
                          hs.opcode == 0xFE || hs.opcode == 0xC0 || hs.opcode == 0xD0 || hs.opcode == 0xD2 ||
                          (hs.opcode <= 0x30 && (hs.opcode & 7) == 0) ||
                          (hs.opcode == 0x0F && ((hs.opcode2 >= 0x90 && hs.opcode2 <= 0x9F) || hs.opcode2 == 0xB0 || hs.opcode2 == 0xC0));
    if (!StoresToMemory(hs)) return 0;
    if (byteForm) return 1;
    if (hs.opcode == 0x0F) {
        switch (hs.opcode2) {
            case 0x11: return (hs.flags & F_PREFIX_REPX) ? 4 : (hs.flags & F_PREFIX_REPNZ) ? 8 : 16;
            case 0x13: case 0x17: case 0xD6: return 8;
            case 0x7E: return hs.rex_w ? 8 : 4;
            case 0x29: case 0x2B: case 0x7F: case 0xE7: return 16;
            default: break;
        }
    }
    return hs.rex_w ? 8 : (hs.flags & F_PREFIX_66) ? 2 : 4;
}

// Whether `hs` writes its memory operand (StoreWidth).
bool StoresToMemory(const hde64s& hs) {
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3) return false;
    switch (hs.opcode) {
        case 0x88: case 0x89: case 0xC6: case 0xC7: case 0x86: case 0x87:
        case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19:
        case 0x20: case 0x21: case 0x28: case 0x29: case 0x30: case 0x31:
        case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
            return true;
        case 0x80: case 0x81: case 0x83:
            return hs.modrm_reg != 7;
        case 0xF6: case 0xF7:
            return hs.modrm_reg == 2 || hs.modrm_reg == 3;
        case 0xFE: case 0xFF:
            return hs.modrm_reg <= 1;
        case 0x0F:
            return hs.opcode2 == 0x11 || hs.opcode2 == 0x13 || hs.opcode2 == 0x17 || hs.opcode2 == 0x29 || hs.opcode2 == 0x2B ||
                   hs.opcode2 == 0x7F || hs.opcode2 == 0xD6 || hs.opcode2 == 0xE7 || (hs.opcode2 >= 0x90 && hs.opcode2 <= 0x9F) ||
                   (hs.opcode2 == 0x7E && (hs.flags & F_PREFIX_66)) || hs.opcode2 == 0xC3 || hs.opcode2 == 0xB0 || hs.opcode2 == 0xB1 ||
                   hs.opcode2 == 0xC0 || hs.opcode2 == 0xC1;
        default:
            return false;
    }
}

// Whether the last write to `reg` before `before`, in the function's code read
// in address order, is `xor r32, r32` of it.
bool Zeroed(const std::vector<Instruction>& function, unsigned reg, std::uintptr_t before) {
    std::optional<std::uintptr_t> zeroAt;
    for (const Instruction& i : function) {
        const hde64s& hs = i.hs;
        if (i.at >= before || !WritesGpr(hs, reg)) continue;
        const bool zero = (hs.opcode == 0x31 || hs.opcode == 0x33) && hs.modrm_mod == 3 && Reg(hs) == reg && Rm(hs) == reg;
        zeroAt = zero ? std::optional<std::uintptr_t>(i.at) : std::nullopt;
    }
    if (!zeroAt) return false;
    // Nothing between the xor and the store writes the register (the xor is
    // the last write), so a path inside that stretch keeps the zero. A branch
    // from outside it (before the xor, or after the store) landing inside may
    // bring something else: not read as zero.
    for (const Instruction& i : function) {
        if (i.at >= *zeroAt && i.at < before) continue;
        const hde64s& hs = i.hs;
        std::int64_t rel = 0;
        if ((hs.opcode >= 0x70 && hs.opcode <= 0x7F) || hs.opcode == 0xEB) rel = static_cast<std::int8_t>(hs.imm.imm8);
        else if (hs.opcode == 0xE9 || (hs.opcode == 0x0F && hs.opcode2 >= 0x80 && hs.opcode2 <= 0x8F)) rel = static_cast<std::int32_t>(hs.imm.imm32);
        else continue;
        const auto to = static_cast<std::uintptr_t>(static_cast<std::int64_t>(i.at) + hs.len + rel);
        if (to > *zeroAt && to <= before) return false;
    }
    return true;
}

// Whether `at` is an epilogue: SSE registers restored from the stack (Far Cry
// 4 and Primal restore xmm7), the add to rsp, pops and a ret. Nothing there
// writes a general register before its pop.
bool Epilogue(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    if (!at) return false;
    bool added = false;
    for (const Instruction& i : Decode(mem, at, 0x30)) {
        const hde64s& hs = i.hs;
        if (hs.opcode == 0xC3) return added;
        if (hs.rex_w && (hs.opcode == 0x81 || hs.opcode == 0x83) && hs.modrm_mod == 3 && hs.modrm_reg == 0 && Rm(hs) == 4) {
            added = true;
            continue;
        }
        if (added) {
            if (!(hs.opcode >= 0x58 && hs.opcode <= 0x5F && !(hs.flags & F_MODRM))) return false;
            continue;
        }
        // Before the add: only SSE restores from the stack.
        if (!(hs.opcode == 0x0F && (hs.opcode2 == 0x28 || hs.opcode2 == 0x10) && Slot(hs) && Slot(hs)->first == 4)) return false;
    }
    return false;
}

// The event form (Far Cry Primal), read at `anchor`, the
// `mov rcx, [rcx+d]; mov rax, [rcx]; call [rax+slot]` that sends it.
std::optional<Site> ReadEventSite(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t anchor) {
    std::array<std::uint8_t, 10> b{};
    if (!mem.Read(anchor, b.data(), b.size())) return std::nullopt;
    const cameraunlock::memory::Range part = code.PartAt(anchor);
    const std::uintptr_t root = code.RootOf(anchor);
    if (!part.begin || !root) return std::nullopt;
    const std::vector<Instruction> run = Decode(mem, part.begin, anchor + b.size() - part.begin);
    if (run.size() < 4 || run.back().at + run.back().hs.len != anchor + b.size() || run[run.size() - 3].at != anchor) return std::nullopt;
    const std::optional<std::int64_t> frame = FrameBase(mem, root);
    // A stack slot as an offset from rsp.
    const auto stack = [&](const hde64s& hs) -> std::optional<std::int64_t> {
        const auto s = Slot(hs);
        if (!s) return std::nullopt;
        if (s->first == 4) return s->second;
        if (s->first == 5 && frame) return *frame + s->second;
        return std::nullopt;
    };

    // Both offsets are signed bytes; a negative one is not this shape.
    if (b[3] >= 0x80 || b[9] >= 0x80) return std::nullopt;
    Event ev;
    ev.dispatcher = b[3];
    ev.dispatchCall = b[9];
    std::optional<std::int64_t> base, copy, idAt;
    std::size_t idK = 0;
    std::optional<unsigned> owner;
    enum class Rax { Unknown, Vtable, Id, Global };
    Rax rax = Rax::Unknown;
    std::uintptr_t raxGlobal = 0, raxVtable = 0;
    std::uint8_t raxSize = 0;
    bool rcxEntity = false;
    std::optional<std::pair<unsigned, std::int64_t>> xmmFrom[16];
    std::optional<unsigned> negatedBy[16];
    struct XmmStore {
        unsigned reg;
        std::int64_t at;
        std::optional<unsigned> mask;  // the register it was xor'd with, for one stored negated
        std::pair<unsigned, std::int64_t> from;
    };
    std::vector<XmmStore> xmmStores;
    struct IntStore {
        std::int64_t at;
        std::uint8_t size;
        std::uintptr_t global;
        std::int64_t value;
        std::optional<unsigned> zeroReg;
        std::size_t k;
    };
    std::vector<IntStore> intStores;
    // Other stores to the stack, as offsets from rsp and widths: refused
    // inside the event.
    std::vector<std::pair<std::int64_t, std::size_t>> otherStores;

    for (std::size_t k = 0; k + 3 < run.size(); ++k) {
        const Instruction& in = run[k];
        const hde64s& hs = in.hs;
        const bool word = (hs.flags & F_PREFIX_66) != 0;
        if (hs.opcode == 0x8D && hs.rex_w && Reg(hs) == 0 && RipAt(in)) {
            raxVtable = *RipAt(in);
            rax = Rax::Vtable;
        } else if (hs.opcode == 0x8D && hs.rex_w && Reg(hs) == 2 && stack(hs)) {
            copy = stack(hs);
        } else if (hs.opcode == 0x8B && hs.rex_w && Reg(hs) == 1 && BaseDisp(hs) && BaseDisp(hs)->first != 1 && BaseDisp(hs)->first != 4 &&
                   BaseDisp(hs)->first != 5 && BaseDisp(hs)->first != 0 && BaseDisp(hs)->second >= 0) {
            owner = BaseDisp(hs)->first;
            ev.entity = static_cast<std::uint32_t>(BaseDisp(hs)->second);
            rcxEntity = true;
        } else if (hs.opcode == 0x8B && hs.rex_w && Reg(hs) == 0 && BaseDisp(hs) && *BaseDisp(hs) == std::pair<unsigned, std::int64_t>{1, 0}) {
            if (!rcxEntity) return std::nullopt;
            rax = Rax::Id;
        } else if (hs.opcode == 0x8B && !hs.rex_w && !word && Reg(hs) == 0 && RipAt(in)) {
            rax = Rax::Global;
            raxGlobal = *RipAt(in);
            raxSize = 4;
        } else if (hs.opcode == 0x0F && hs.opcode2 == 0xB7 && Reg(hs) == 0 && RipAt(in)) {
            rax = Rax::Global;
            raxGlobal = *RipAt(in);
            raxSize = 2;
        } else if (hs.opcode == 0x89 && hs.modrm_mod != 3 && stack(hs)) {
            const std::int64_t at = *stack(hs);
            const std::uint8_t size = hs.rex_w ? 8 : word ? 2 : 4;
            if (Reg(hs) == 0) {
                // The vtable is the one stored first at the event's base,
                // not the last lea into rax.
                if (rax == Rax::Vtable && size == 8 && !base) {
                    base = at;
                    ev.vtable = raxVtable;
                }
                else if (rax == Rax::Id && size == 8) {
                    idAt = at;
                    idK = k;
                }
                else if (rax == Rax::Global && size <= raxSize) intStores.push_back({at, size, raxGlobal, 0, std::nullopt, k});
                else return std::nullopt;
            } else {
                intStores.push_back({at, size, 0, 0, Reg(hs), k});
            }
        } else if (hs.opcode == 0x88 && hs.modrm_mod != 3 && stack(hs) && ((hs.flags & F_PREFIX_REX) || Reg(hs) < 4)) {
            // A byte register's store (Far Cry 4 stores sil at +0x14): as the
            // full register's for Zeroed, which only takes a zeroed one.
            if (Reg(hs) == 0) return std::nullopt;  // al: what rax holds is not tracked by the byte
            intStores.push_back({*stack(hs), 1, 0, 0, Reg(hs), k});
        } else if ((hs.opcode == 0xC7 || hs.opcode == 0xC6) && hs.modrm_reg == 0 && hs.modrm_mod != 3 && stack(hs)) {
            const std::uint8_t size = hs.opcode == 0xC6 ? 1 : hs.rex_w ? 8 : word ? 2 : 4;
            const std::int64_t value = hs.opcode == 0xC6 ? static_cast<std::int8_t>(hs.imm.imm8)
                                       : word            ? static_cast<std::int16_t>(hs.imm.imm16)
                                                         : static_cast<std::int32_t>(hs.imm.imm32);
            intStores.push_back({*stack(hs), size, 0, value, std::nullopt, k});
        } else if (const auto load = MovssLoad(hs); load && load->second.first != 4 && load->second.first != 5) {
            xmmFrom[load->first] = load->second;
            negatedBy[load->first].reset();
        } else if (hs.opcode == 0x0F && hs.opcode2 == 0x57 && !(hs.flags & (F_PREFIX_66 | F_PREFIX_REPX)) && hs.modrm_mod == 3) {
            // xorps x, x zeroes it; a second xor undoes the first.
            if (Reg(hs) == Rm(hs) || negatedBy[Reg(hs)]) {
                xmmFrom[Reg(hs)].reset();
                negatedBy[Reg(hs)].reset();
            } else {
                negatedBy[Reg(hs)] = Rm(hs);
            }
        } else if (Sse(hs, 0x11, true, Reg(hs)) && stack(hs)) {
            const unsigned x = Reg(hs);
            if (!xmmFrom[x]) return std::nullopt;
            xmmStores.push_back({x, *stack(hs), negatedBy[x], *xmmFrom[x]});
        } else {
            if (const std::size_t width = StoreWidth(hs)) {
                if (const auto at = stack(hs)) otherStores.push_back({*at, width});
                // A store through rbp with the frame unknown may be into the
                // event: it cannot be placed, so the site is not read.
                else if (const auto slot = Slot(hs); slot && slot->first == 5) return std::nullopt;
            }
            // Anything else that writes rax, rcx or an xmm register forgets
            // what it held; a call forgets what it does not keep (xmm0 to 5).
            if (WritesGpr(hs, 0)) rax = Rax::Unknown;
            if (WritesGpr(hs, 1)) rcxEntity = false;
            if (hs.opcode == 0xE8 || (hs.opcode == 0xFF && (hs.flags & F_MODRM) && hs.modrm_reg == 2)) {
                for (unsigned x = 0; x < 6; ++x) {
                    xmmFrom[x].reset();
                    negatedBy[x].reset();
                }
            } else if (hs.opcode == 0x0F && (hs.flags & F_MODRM) && Reg(hs) < 16) {
                xmmFrom[Reg(hs)].reset();
                negatedBy[Reg(hs)].reset();
            }
        }
    }
    if (!ev.vtable || !base || copy != base || !idAt || !owner || !rcxEntity) return std::nullopt;
    // x then y of one float2 in the component, y negated, stored side by side.
    if (xmmStores.size() != 2) return std::nullopt;
    const XmmStore* xs = nullptr;
    const XmmStore* ys = nullptr;
    for (const XmmStore& s : xmmStores) (s.mask ? ys : xs) = &s;
    if (!xs || !ys || ys->at != xs->at + 4 || ys->from.first != xs->from.first || ys->from.second != xs->from.second + 4 ||
        xs->from.second <= 0)
        return std::nullopt;
    const unsigned component = xs->from.first;
    const std::int64_t xy = xs->at - *base, id = *idAt - *base;
    if (xy < 8 || xy + 8 > kEventRoom || id < 8 || id + 8 > kEventRoom || (xy < id + 8 && id < xy + 8)) return std::nullopt;
    ev.xy = static_cast<std::uint32_t>(xy);
    ev.id = static_cast<std::uint32_t>(id);
    ev.size = static_cast<std::uint32_t>(std::max(xy, id) + 8);

    // Any other store reaching the event: a field the parser cannot read.
    for (const auto& [at, width] : otherStores)
        if (at + static_cast<std::int64_t>(width) > *base && at < *base + kEventRoom) return std::nullopt;
    const std::vector<Instruction> function = DecodeFunction(mem, code, root);
    if (!SignMask(mem, function, *ys->mask)) return std::nullopt;
    for (const IntStore& s : intStores) {
        const std::int64_t at = s.at - *base;
        // Stores below the event or from its room up are the update's other
        // locals (Far Cry 4 and Primal keep saved xmm registers just above
        // it); one that starts inside and runs past it is refused.
        if (at < 0 || at >= kEventRoom) continue;
        if (at < 8 || at + s.size > kEventRoom) return std::nullopt;
        // A placeholder the sender's id is written over later.
        if (at == id && s.size == 8 && !s.global && !s.zeroReg && s.k < idK) continue;
        if ((at < ev.xy + 8 && ev.xy < at + s.size) || (at < ev.id + 8 && ev.id < at + s.size)) return std::nullopt;
        if (s.zeroReg && !Zeroed(function, *s.zeroReg, run[s.k].at)) return std::nullopt;
        if (ev.fieldCount == kEventFields) return std::nullopt;
        ev.fields[ev.fieldCount++] = {static_cast<std::uint32_t>(at), s.size, s.global, s.value};
        ev.size = std::max<std::uint32_t>(ev.size, static_cast<std::uint32_t>(at + s.size));
    }

    // The prologue: the component kept, its owner asked for, kept in the
    // register the send reads, then the flag tested.
    if (!KeepsFirstArgument(mem, root, component)) return std::nullopt;
    const std::vector<Instruction> head = Decode(mem, root, 2 * kPrologue);
    std::size_t k = 0;
    // The getter's argument is the last write to rcx before the call, a load
    // from the component itself: through rcx while it still holds the first
    // argument, or through the component's register once it has copied it.
    std::optional<std::uint32_t> ownerField;
    bool rcxIsComponent = true, componentHeld = false;
    for (; k < head.size() && !Call(head[k]); ++k) {
        const hde64s& hs = head[k].hs;
        if (hs.opcode == 0xC3) return std::nullopt;
        const auto at = BaseDisp(hs);
        const bool load = hs.opcode == 0x8B && hs.rex_w && Reg(hs) == 1 && at && at->second > 0 &&
                          ((at->first == 1 && rcxIsComponent) || (at->first == component && componentHeld));
        if (MovReg(hs, component, 1)) componentHeld = rcxIsComponent;
        else if (WritesGpr(hs, component)) componentHeld = false;
        if (WritesGpr(hs, 1)) {
            ownerField = load ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(at->second)) : std::nullopt;
            rcxIsComponent = false;
        }
    }
    if (!ownerField || k + 1 >= head.size() || !MovReg(head[k + 1].hs, *owner, 0)) return std::nullopt;
    ev.ownerField = *ownerField;
    ev.ownerGetter = Follow(mem, CallTarget(head[k]));
    for (std::size_t j = k + 2; j < head.size(); ++j) {
        const hde64s& hs = head[j].hs;
        if (Call(head[j]) || hs.opcode == 0xC3) break;
        if (hs.opcode == 0x80 && hs.modrm_reg == 7 && hs.imm.imm8 == 0 && BaseDisp(hs) && BaseDisp(hs)->first == component &&
            BaseDisp(hs)->second > 0) {
            // Then `je` to the epilogue, the way out of every path.
            if (j + 1 >= head.size()) return std::nullopt;
            const Instruction& je = head[j + 1];
            ev.gate = je.at;
            if (je.hs.opcode == 0x74) ev.done = je.at + je.hs.len + static_cast<std::int8_t>(je.hs.imm.imm8);
            else if (je.hs.opcode == 0x0F && je.hs.opcode2 == 0x84) ev.done = je.at + je.hs.len + static_cast<std::int32_t>(je.hs.imm.imm32);
            else return std::nullopt;
            ev.flag = static_cast<std::uint32_t>(BaseDisp(hs)->second);
            break;
        }
    }
    if (!ev.flag || !Epilogue(mem, ev.done)) return std::nullopt;
    // Up to the gate, the component's and the owner's registers hold what the
    // prologue put in them: only the copy of rcx, then of rax, writes them,
    // and the call between keeps both (neither is a register a call may
    // change, which the copy of rax after it shows for the owner's).
    if (component == *owner || !(component == 3 || (component >= 5 && component <= 7) || component >= 12)) return std::nullopt;
    // Only the first copy into each counts: a later one would copy what rcx
    // or rax hold then.
    bool componentCopied = false, ownerCopied = false;
    for (const Instruction& i : head) {
        if (i.at >= ev.gate) break;
        const hde64s& hs = i.hs;
        if (hs.opcode == 0xE8) continue;
        if (WritesGpr(hs, component)) {
            if (componentCopied || !MovReg(hs, component, 1)) return std::nullopt;
            componentCopied = true;
        }
        if (WritesGpr(hs, *owner)) {
            if (ownerCopied || !MovReg(hs, *owner, 0)) return std::nullopt;
            ownerCopied = true;
        }
    }
    if (!componentCopied || !ownerCopied) return std::nullopt;
    ev.component = static_cast<std::uint8_t>(component);
    ev.owner = static_cast<std::uint8_t>(*owner);
    Site s;
    s.update = root;
    s.position = static_cast<std::uint32_t>(xs->from.second);
    s.event = ev;
    return s;
}

}  // namespace

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code) {
    // `lea rcx, [r+disp32]` with no SIB: 48 or 49, 8D, a ModRM of 10 001 rrr.
    // And the event form's send: `mov rcx, [rcx+d8]; mov rax, [rcx]; call [rax+d8]`,
    // 48 8B 49 d8 48 8B 01 FF 50 d8.
    std::vector<std::uintptr_t> leas, sends;
    constexpr std::size_t kSend = 10;
    const auto scan = [&leas, &sends](const std::uint8_t* b, std::size_t n, std::size_t limit, std::uintptr_t at) {
        for (std::size_t k = 0; k + 3 <= n && k < limit; ++k) {
            if ((b[k] == 0x48 || b[k] == 0x49) && b[k + 1] == 0x8D && (b[k + 2] & 0xF8) == 0x88 && (b[k + 2] & 7) != 4)
                leas.push_back(at + k);
            if (k + kSend <= n && b[k] == 0x48 && b[k + 1] == 0x8B && b[k + 2] == 0x49 && b[k + 4] == 0x48 && b[k + 5] == 0x8B &&
                b[k + 6] == 0x01 && b[k + 7] == 0xFF && b[k + 8] == 0x50)
                sends.push_back(at + k);
        }
    };
    constexpr std::size_t kChunk = 0x100000, kPage = 0x1000, kOver = kSend;
    std::vector<std::uint8_t> buffer(kChunk + kOver);
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kOver, r.end - at);
            if (want < 3) continue;
            if (mem.Read(at, buffer.data(), want)) {
                scan(buffer.data(), want, kChunk, at);
                continue;
            }
            // A protected or uncommitted stretch: read it page by page and
            // skip only what fails.
            for (std::uintptr_t page = at; page < at + std::min<std::size_t>(kChunk, r.end - at); page += kPage) {
                std::size_t n = std::min<std::size_t>(kPage + kOver, r.end - page);
                if (!mem.Read(page, buffer.data(), n)) {
                    // The next page may be the one that fails.
                    n = std::min<std::size_t>(kPage, r.end - page);
                    if (!mem.Read(page, buffer.data(), n)) continue;
                }
                if (n >= 3) scan(buffer.data(), n, kPage, page);
            }
        }
    }
    std::vector<Site> found;
    for (const std::uintptr_t lea : leas) {
        if (const std::optional<Site> s = ReadSite(mem, code, lea)) found.push_back(*s);
        else if (const std::optional<Site> c = ReadCopySite(mem, code, lea)) found.push_back(*c);
    }
    for (const std::uintptr_t send : sends) {
        const std::optional<Site> e = ReadEventSite(mem, code, send);
        if (!e) continue;
        // An update that sends its place twice is one update.
        const bool seen = std::any_of(found.begin(), found.end(), [&](const Site& f) {
            return f.event && f.update == e->update && f.position == e->position && f.event->vtable == e->event->vtable;
        });
        if (!seen) found.push_back(*e);
    }
    if (found.empty())
        return {std::nullopt, "no weapon publishes a float2 to the HUD, behind a threshold test on its y half or as a copy of it on "
                              "the stack, and no crosshair update sends one in an event (" + std::to_string(leas.size()) +
                              " lea rcx sites and " + std::to_string(sends.size()) + " event sends read)"};
    if (found.size() > 1) return {std::nullopt, std::to_string(found.size()) + " functions publish the crosshair the way the weapon's reticle update does"};
    return {found.front(), {}};
}

std::vector<std::string> Describe(const Site& s, std::uintptr_t base) {
    char line[400];
    if (s.event) {
        const Event& e = *s.event;
        std::snprintf(line, sizeof(line),
                      "reticle: the crosshair update RVA 0x%llx keeps the place at +0x%x (sent while +0x%x is set) and sends the HUD an event "
                      "(vtable RVA 0x%llx, 0x%x bytes, x, y at +0x%x, id at +0x%x, %zu more fields) through slot 0x%x of the owner's "
                      "+0x%x +0x%x, the owner from RVA 0x%llx on +0x%x; its flag test RVA 0x%llx",
                      static_cast<unsigned long long>(s.update - base), s.position, e.flag, static_cast<unsigned long long>(e.vtable - base),
                      e.size, e.xy, e.id, e.fieldCount, e.dispatchCall, e.entity, e.dispatcher,
                      static_cast<unsigned long long>(e.ownerGetter - base), e.ownerField, static_cast<unsigned long long>(e.gate - base));
        return {line};
    }
    std::snprintf(line, sizeof(line),
                  "reticle: the weapon's reticle update RVA 0x%llx keeps the crosshair at +0x%x and publishes it to the HUD property at +0x%x "
                  "through RVA 0x%llx%s",
                  static_cast<unsigned long long>(s.update - base), s.position, s.property,
                  static_cast<unsigned long long>(s.publish - base),
                  s.insidePublish ? ", moved only inside the update's own publish" : "");
    return {line};
}

}  // namespace uht::dunia::reticle
