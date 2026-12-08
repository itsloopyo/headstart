// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "code.h"
#include "discover.h"

// The instruction shapes discovery reads the game's code by, and how it
// settles on one answer. Internal to the discover_*.cpp files.
namespace uht::obscure::found::match {

using namespace code;

[[noreturn]] inline void Fail(const std::string& why) { throw std::runtime_error(why); }

inline std::string Hex(std::uintptr_t v) {
    char s[16];
    std::snprintf(s, sizeof(s), "%X", static_cast<unsigned>(v));
    return s;
}

inline std::string List(const std::vector<std::uintptr_t>& v) {
    std::string s;
    for (std::size_t i = 0; i < v.size() && i < 6; ++i) s += (i ? " " : "") + Hex(v[i]);
    if (v.size() > 6) s += " ...";
    return s;
}

inline std::vector<std::uintptr_t> Distinct(std::vector<std::uintptr_t> v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

// The one value every finding agrees on; fails on none or a disagreement.
inline std::uintptr_t Agreed(const std::vector<std::uintptr_t>& v, const std::string& what) {
    const auto d = Distinct(v);
    if (d.size() != 1) Fail(what + ": " + std::to_string(d.size()) + " different answers (" + List(d) + ")");
    return d[0];
}

inline std::uintptr_t Vtable(const Code& code, const std::string& name) {
    const auto v = code.Vtables(".?AV" + name + "@@");
    if (v.size() != 1) Fail(std::to_string(v.size()) + " vtables for the RTTI class " + name + " (" + List(v) + ")");
    return v[0];
}

inline std::uintptr_t Disp(const Insn& in) { return static_cast<std::uintptr_t>(static_cast<std::uint32_t>(in.disp)); }

// x87 single-precision memory forms.
inline bool Fld(const Insn& in) { return in.opcode == 0xD9 && in.HasMemory() && in.reg == 0; }
inline bool Fstp(const Insn& in) { return in.opcode == 0xD9 && in.HasMemory() && in.reg == 3; }
inline bool Fmul(const Insn& in) { return in.opcode == 0xD8 && in.HasMemory() && in.reg == 1; }
inline bool Fadd(const Insn& in) { return in.opcode == 0xD8 && in.HasMemory() && in.reg == 0; }
inline bool Fild(const Insn& in) { return in.opcode == 0xDB && in.HasMemory() && in.reg == 0; }
inline bool Fidiv(const Insn& in) { return in.opcode == 0xDA && in.HasMemory() && in.reg == 6; }

inline bool At(const Insn& in, int base, std::uintptr_t disp) {
    return in.HasMemory() && in.base == base && in.index < 0 && Disp(in) == disp;
}
inline bool On(const Insn& in, int base) { return in.HasMemory() && in.base == base && in.index < 0; }

// mov r32, r/m32 from memory: the register written, else -1.
inline int Load(const Insn& in) { return in.opcode == 0x8B && in.HasMemory() ? in.reg : -1; }
// mov r32, [abs32] (8B or A1): the address, else 0.
inline std::uintptr_t AbsLoad(const Insn& in, int* reg = nullptr) {
    if (in.opcode == 0xA1 && in.has_imm) {
        if (reg) *reg = kEax;
        return static_cast<std::uint32_t>(in.imm);
    }
    if (in.opcode == 0x8B && in.IsAbsolute()) {
        if (reg) *reg = in.reg;
        return Disp(in);
    }
    return 0;
}
// mov [abs32], r32 (89 or A3): the address, else 0.
inline std::uintptr_t AbsStore(const Insn& in) {
    if (in.opcode == 0xA3 && in.has_imm) return static_cast<std::uint32_t>(in.imm);
    if (in.opcode == 0x89 && in.IsAbsolute()) return Disp(in);
    return 0;
}
inline bool MovRegReg(const Insn& in, int to, int from) {
    return in.has_modrm && in.mod == 3 && ((in.opcode == 0x8B && in.reg == to && in.rm == from) || (in.opcode == 0x89 && in.rm == to && in.reg == from));
}
// The immediate of a dword-operand instruction (81, 3D, 68, 69, C7, B8+r and
// the like) as these matchers have always read it: under a 66 prefix the
// word as it is encoded, not sign-extended; 83, 6A and 6B's byte
// sign-extended to 32 bits.
inline std::uint32_t Imm32(const Insn& in) {
    const bool widened = in.opcode == 0x83 || in.opcode == 0x6A || in.opcode == 0x6B;
    return in.opsize16 && !widened ? static_cast<std::uint16_t>(in.imm) : static_cast<std::uint32_t>(in.imm);
}
inline bool MovEcxImm(const Insn& in) { return in.opcode == 0xB9 && in.has_imm; }
inline bool PushReg(const Insn& in, int r = -1) { return in.opcode >= 0x50 && in.opcode <= 0x57 && (r < 0 || static_cast<int>(in.opcode) - 0x50 == r); }
inline int Pushed(const Insn& in) { return PushReg(in) ? static_cast<int>(in.opcode) - 0x50 : -1; }
inline bool PushImm(const Insn& in, std::uint32_t v) { return (in.opcode == 0x6A || in.opcode == 0x68) && in.has_imm && Imm32(in) == v; }
inline bool CallReg(const Insn& in, int r = -1) { return CallRegister(in) && (r < 0 || in.rm == r); }
inline bool Je(const Insn& in) { return in.opcode == 0x74 || (in.map == 1 && in.opcode2 == 0x84); }
inline bool Jcc(const Insn& in) { return (in.opcode >= 0x70 && in.opcode <= 0x7F) || (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F); }
// cmp r/m32, imm (83 /7 or 81 /7), or cmp eax, imm32 (3D).
inline bool CmpImm(const Insn& in) { return ((in.opcode == 0x83 || in.opcode == 0x81) && in.reg == 7) || in.opcode == 0x3D; }
inline bool CmpRegImm(const Insn& in, int r) { return (CmpImm(in) && in.opcode != 0x3D && in.mod == 3 && in.rm == r) || (in.opcode == 0x3D && r == kEax); }
// mov dword [m], imm32 (C7 /0).
inline bool StoreImm(const Insn& in) { return in.opcode == 0xC7 && in.HasMemory() && in.reg == 0 && in.has_imm; }
// mov [m], r32 (89 /r).
inline bool Store(const Insn& in) { return in.opcode == 0x89 && in.HasMemory(); }

inline std::size_t IndexOf(const std::vector<Insn>& body, std::uintptr_t at) {
    for (std::size_t i = 0; i < body.size(); ++i)
        if (body[i].rva == at) return i;
    Fail("no instruction at " + Hex(at) + " in the function at " + Hex(body.empty() ? 0 : body[0].rva));
}

// A call through a vtable on the ecx loaded just before: mov ecx, <src>;
// mov rV, [ecx]; mov rF, [rV + slot]; call rF. The slot, else nothing.
inline std::optional<std::uintptr_t> VtableCall(const std::vector<Insn>& b, std::size_t k) {
    if (k < 2 || !CallReg(b[k])) return std::nullopt;
    const int f = b[k].rm;
    // Arguments may be pushed between the slot load and the call.
    for (std::size_t j = k; j-- > 0 && k - j <= 6;) {
        if (Load(b[j]) == f && On(b[j], b[j].base) && b[j].base >= 0) {
            const int v = b[j].base;
            for (std::size_t i = j; i-- > 0 && j - i <= 3;)
                if (Load(b[i]) == v && At(b[i], kEcx, 0)) return Disp(b[j]);
            return std::nullopt;
        }
    }
    return std::nullopt;
}

// The global the class with vtable `vtable` is kept in: its constructor
// stores the vtable, and the code that calls that constructor stores what it
// made into one global.
inline std::uintptr_t SingletonGlobal(const Code& code, std::uintptr_t vtable, const std::string& what) {
    std::vector<std::uintptr_t> globals;
    for (const std::uintptr_t site : code.Naming(static_cast<std::uint32_t>(vtable))) {
        const Insn in = Decode(site).value();
        if (!StoreImm(in) || Imm32(in) != vtable || in.index >= 0 || in.disp != 0) continue;
        const std::uintptr_t ctor = code.FunctionOf(site);
        for (const std::uintptr_t call : code.CallsTo(ctor)) {
            std::uintptr_t at = Next(Decode(call).value());
            for (int n = 0; n < 10; ++n) {
                const std::optional<Insn> next = Decode(at);
                if (!next || Ret(*next) || Call(*next)) break;
                if (const std::uintptr_t g = AbsStore(*next)) {
                    globals.push_back(g);
                    break;
                }
                at = Next(*next);
            }
        }
    }
    return Agreed(globals, "the global " + what + " is kept in");
}

// CGame::Draw's instructions, and the index of its call to the level's Render.
inline std::pair<std::vector<Insn>, std::size_t> GameDraw(const Code& code, const Core& core) {
    auto draw = code.Body(code.FunctionOf(core.levelSetCameraReturn));
    for (std::size_t k = 0; k < draw.size(); ++k)
        if (draw[k].rva >= core.levelSetCameraReturn && Call(draw[k]) && draw[k].target == core.draw) return {std::move(draw), k};
    Fail("CGame::Draw no longer reads with its level Render after SetCamera");
}

// A list the game walks with a cursor kept in the list, read off the two
// functions that move it. Rewind copies the list's first node into the
// cursor and returns. Next returns 0 when the cursor is empty; otherwise it
// moves the cursor to the node's link and returns the node's item. The
// first, link and item offsets are read off their loads.
struct ListLayout {
    std::uintptr_t first = 0, item = 0, link = 0;
};

inline ListLayout ReadList(const Code& code, std::uintptr_t rewind, std::uintptr_t next, const std::string& what) {
    const auto r = code.Body(rewind, 3), n = code.Body(next, 8);
    const auto bad = [&](const char* which, std::uintptr_t at) { Fail(what + ": its " + which + " at " + Hex(at) + " is not a list cursor's"); };
    // A plain ret: both are called with nothing on the stack.
    const auto ret = [](const Insn& in) { return in.opcode == 0xC3; };
    if (r.size() != 3 || Load(r[0]) != kEax || !On(r[0], kEcx) || !Store(r[1]) || r[1].reg != kEax || !On(r[1], kEcx) || !ret(r[2]))
        bad("rewind", rewind);
    const std::uintptr_t cursor = Disp(r[1]);
    const bool test = n.size() == 8 && n[1].opcode == 0x85 && n[1].mod == 3 && n[1].reg == kEax && n[1].rm == kEax;
    const int link = n.size() == 8 ? Load(n[4]) : -1;
    if (!test || !At(n[0], kEcx, cursor) || Load(n[0]) != kEax || n[2].opcode != 0x75 || n[2].target != n[4].rva || !ret(n[3]) || link < 0 ||
        link == kEax || link == kEcx || !On(n[4], kEax) || !Store(n[5]) || n[5].reg != link || !At(n[5], kEcx, cursor) ||
        Load(n[6]) != kEax || !On(n[6], kEax) || !ret(n[7]))
        bad("next", next);
    return {Disp(r[0]), Disp(n[6]), Disp(n[4])};
}

}  // namespace uht::obscure::found::match
