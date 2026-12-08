// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code_shape.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace uht::four_a {

namespace insn = cameraunlock::memory::x64::insn;

bool LeavesLine(const Insn& in) {
    if (in.opcode == 0xE8 || in.opcode == 0xE9 || in.opcode == 0xEB || in.opcode == 0xC3 || in.opcode == 0xC2) return true;
    return in.opcode == 0xFF && in.has_modrm && in.reg >= 2 && in.reg <= 5;
}

bool MayWrite(const std::uint8_t* code, const Insn& in, int reg) {
    const auto is = [&](int r, bool byteForm) { return r == reg || (byteForm && r >= 4 && r <= 7 && r - 4 == reg); };
    const std::uint8_t o = in.opcode, x = in.reg;
    const bool regOp = in.has_modrm, rmReg = in.has_modrm && in.mod == 3;
    if (in.vex) return true;
    if (o == 0x0F) {
        // The decoder reports 0F 38 xx and 0F 3A xx as 0F xx, so the map and an
        // F3 prefix are read off the bytes ahead of the opcode.
        bool f3 = false;
        std::size_t i = 0;
        for (; i < in.len && code[i] != 0x0F; ++i) f3 = f3 || code[i] == 0xF3;
        const std::uint8_t map = i + 1 < in.len && (code[i + 1] == 0x38 || code[i + 1] == 0x3A) ? code[i + 1] : 0x0F;
        const std::uint8_t t = in.opcode2;
        if (map == 0x38) return (t == 0xF0 || t == 0xF1 || t == 0xF6) && regOp && x == reg;
        if (map == 0x3A) return (t >= 0x14 && t <= 0x17 && rmReg && in.rm == reg) || ((t == 0x61 || t == 0x63) && reg == 1);
        if (t >= 0xC8 && t <= 0xCF) return ((t & 7) | (in.rex_b ? 8 : 0)) == reg;
        if (t == 0xA2) return reg <= 3;
        if (t == 0x31 || t == 0x33) return reg == 0 || reg == 2;
        if (t == 0x01) return rmReg && reg <= 2;
        if (t == 0x05) return reg == 0 || reg == 1 || reg == 11;
        if (t == 0x7E) return !f3 && rmReg && in.rm == reg;
        if ((t >= 0x40 && t <= 0x4F) || t == 0xAF || (t >= 0xB6 && t <= 0xB8) || (t >= 0xBC && t <= 0xBF) || t == 0x2C ||
            t == 0x2D || t == 0x50 || t == 0xD7 || t == 0xC5)
            return regOp && x == reg;
        if (t == 0xC0 || t == 0xC1) return (regOp && is(x, t == 0xC0)) || (rmReg && is(in.rm, t == 0xC0));
        if (t == 0xB0 || t == 0xB1) return reg == 0 || (rmReg && is(in.rm, t == 0xB0));
        if (t >= 0x90 && t <= 0x9F) return rmReg && is(in.rm, true);
        if (t == 0xA4 || t == 0xA5 || t == 0xAB || t == 0xAC || t == 0xAD || t == 0xB3 || t == 0xBA || t == 0xBB)
            return rmReg && in.rm == reg;
        if (t == 0xC7) return (rmReg && in.rm == reg) || (!rmReg && x == 1 && (reg == 0 || reg == 2));
        return false;
    }
    if (insn::Clobbers(in, reg)) return true;
    if (o >= 0xB0 && o <= 0xB7) return is((o & 7) | (in.rex_b ? 8 : 0), !in.rex_b);
    if (o == 0x90 && !in.rex_b) return false;
    if ((o >= 0x58 && o <= 0x5F) || (o >= 0x90 && o <= 0x97)) return ((o & 7) | (in.rex_b ? 8 : 0)) == reg || (o >= 0x90 && reg == 0);
    if (o == 0x98 || o == 0x9F || o == 0xA0 || o == 0xA1 || o == 0xD7) return reg == 0;
    if (o == 0x99) return reg == 2;
    if (o >= 0xA4 && o <= 0xAF && o != 0xA8 && o != 0xA9) {
        const bool lods = o == 0xAC || o == 0xAD;
        return reg == 1 || (reg == 6 && (o <= 0xA7 || lods)) || (reg == 7 && !lods) || (reg == 0 && lods);
    }
    if (o == 0xC8 || o == 0xC9) return reg == 4 || reg == 5;
    if (o >= 0xE0 && o <= 0xE2) return reg == 1;
    if (o < 0x40 && (o & 0x38) != 0x38 && (o & 7) <= 5) {
        const bool byteForm = (o & 1) == 0;
        if ((o & 7) >= 4) return reg == 0;
        return (o & 2) ? regOp && is(x, byteForm) : rmReg && is(in.rm, byteForm);
    }
    if (o == 0x63 || o == 0x69 || o == 0x6B) return regOp && x == reg;
    if (o == 0x8A || o == 0x86) return (regOp && is(x, true)) || (o == 0x86 && rmReg && is(in.rm, true));
    if (o == 0x87) return (regOp && x == reg) || (rmReg && in.rm == reg);
    if (o == 0x88 || o == 0x89 || o == 0x8C) return rmReg && is(in.rm, o == 0x88);
    if (o >= 0x80 && o <= 0x83) return x != 7 && rmReg && is(in.rm, o != 0x81 && o != 0x83);
    if (o == 0xC0 || o == 0xC1 || (o >= 0xD0 && o <= 0xD3)) return rmReg && is(in.rm, (o & 1) == 0);
    if (o == 0xC6 || o == 0xC7 || o == 0x8F) return rmReg && is(in.rm, o == 0xC6);
    if (o == 0xF6 || o == 0xF7) return x >= 4 ? reg == 0 || reg == 2 : (x == 2 || x == 3) && rmReg && is(in.rm, o == 0xF6);
    if (o == 0xFE || o == 0xFF) return x <= 1 && rmReg && is(in.rm, o == 0xFE);
    return false;
}

namespace shape {

std::string Hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "0x%X", v);
    return b;
}

bool HighByte(const std::uint8_t* code, const Insn& in, int r) {
    if (r < 4 || r > 7) return false;
    std::size_t i = 0;
    while (i < in.len && (code[i] == 0x66 || code[i] == 0x67 || code[i] == 0xF0 || code[i] == 0xF2 || code[i] == 0xF3 || code[i] == 0x2E ||
                          code[i] == 0x3E || code[i] == 0x26 || code[i] == 0x36 || code[i] == 0x64 || code[i] == 0x65))
        ++i;
    return i == in.len || (code[i] & 0xF0) != 0x40;
}

bool MayWriteXmm(const Insn& in, int reg) {
    if (in.vex || IsAnyCall(in)) return true;
    if (in.map == 0 || !in.has_modrm) return false;
    if (in.map != 1) return in.reg == reg;
    if (in.opcode2 == 0x11 || in.opcode2 == 0x29 || in.opcode2 == 0x13 || in.opcode2 == 0x17 || in.opcode2 == 0x2B ||
        (in.opcode2 == 0xD6 && in.opsize16))
        return !in.HasMemory() && in.rm == reg;
    if (in.opcode2 == 0x2E || in.opcode2 == 0x2F) return false;
    return in.reg == reg;
}

std::set<std::uint32_t> FunctionsReading(const Analysis& an, std::uint32_t rva) {
    std::set<std::uint32_t> fns;
    for (const auto& ref : an.RipTo(rva))
        if (const std::uint32_t f = an.PrimaryOf(ref.site)) fns.insert(f);
    return fns;
}

bool StringOnce(const Image& img, const char* text, std::uint32_t& at, Fail& fail) {
    const std::vector<std::uint32_t> found = img.Find(img.Rdata(), text, std::strlen(text) + 1);
    if (found.size() != 1) return fail("the string \"%s\" is in .rdata %zu times, not once", text, found.size());
    at = found[0];
    return true;
}

bool FunctionReferencing(const Image& img, const Analysis& an, const char* text, std::uint32_t& fn, std::uint32_t& stringRva, Fail& fail) {
    if (!StringOnce(img, text, stringRva, fail)) return false;
    const std::set<std::uint32_t> fns = FunctionsReading(an, stringRva);
    if (fns.size() != 1) return fail("%zu functions reference \"%s\", not one", fns.size(), text);
    fn = *fns.begin();
    return true;
}

RcxAt RcxAtSite(const Analysis& an, std::uint32_t site, std::uint32_t& staticRva) {
    const cameraunlock::memory::x64::Chunk* chunk = an.ChunkAt(site);
    if (!chunk) return RcxAt::Other;
    const Insns& fn = an.Function(chunk->primary);
    const std::size_t idx = Analysis::IndexOf(fn, site);
    if (idx == SIZE_MAX) return RcxAt::Other;
    for (std::size_t i = idx; i-- > 0 && fn[i].rva >= chunk->begin;) {
        const Insn& in = fn[i];
        if (!insn::Clobbers(in, insn::kRcx)) continue;
        if (insn::IsLea(in, insn::kRcx) && in.IsRipRelative()) {
            staticRva = in.RipTarget();
            return RcxAt::Static;
        }
        // mov rcx, reg, where the function saved its rcx in reg.
        if (in.opcode == 0x8B || in.opcode == 0x89) {
            const int src = in.opcode == 0x8B ? in.rm : in.reg;
            if (insn::IsMovRegReg(in, insn::kRcx, src))
                for (const Insn& s : fn)
                    if (insn::IsMovRegReg(s, src, insn::kRcx)) return RcxAt::Own;
        }
        return RcxAt::Other;
    }
    return RcxAt::Own;
}

}  // namespace shape
}  // namespace uht::four_a
