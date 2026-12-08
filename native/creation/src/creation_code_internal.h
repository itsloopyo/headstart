// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "creation_code.h"

// What the code finders in creation_code_*.cpp share: a straight-line
// follower of registers, the calls a function makes and what they are
// handed, and the settings, strings and singletons the finders anchor on.
namespace uht::creation::code {

using cameraunlock::memory::Insn;
using cameraunlock::memory::x64::Insns;
namespace insn = cameraunlock::memory::x64::insn;

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4, kRbp = 5, kR8 = 8, kR9 = 9;

// rbx, rbp, rsi, rdi and r12-r15, which a call leaves as it found them.
bool Nonvolatile(int r);

// What each register holds as a function is followed in a straight line: an
// offset into the object the function was handed in rcx, or nothing known.
struct Regs {
    std::array<std::optional<std::int64_t>, 16> off;

    static Regs Entry() {
        Regs r;
        r.off[kRcx] = 0;
        return r;
    }

    void Step(const Insn& in) {
        std::optional<std::int64_t> result;
        int dst = Insn::kNone;
        if (in.opcode == 0x8D && in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
            off[in.base]) {
            dst = in.reg;
            result = *off[in.base] + in.disp;
        } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
            dst = to;
            result = off[in.opcode == 0x8B ? in.rm : in.reg];
        } else if ((in.opcode == 0x81 || in.opcode == 0x83) && in.rex_w && in.has_modrm && in.mod == 3 && (in.reg & 7) == 0 &&
                   in.has_imm && off[in.rm]) {
            dst = in.rm;
            result = *off[in.rm] + in.imm;
        }
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) off[r].reset();
        if (dst != Insn::kNone) off[dst] = result;
    }
};

// An instruction that takes its memory operand as a source.
bool ReadsMemory(const Insn& in);

// Reads its memory operand and writes it back: an ALU op, inc, dec, not,
// neg, a shift, xchg, xadd, cmpxchg, a bit set, or setcc.
bool ChangesInPlace(const Insn& in);

bool IsFloatLoad(const Insn& in);
bool IsFloatStore(const Insn& in);

std::string Hex(std::uint64_t v);

template <typename C>
std::string List(const C& values) {
    std::string out;
    for (const auto& v : values) out += (out.empty() ? "" : ", ") + Hex(v);
    return out;
}

// RVAs where `text` sits as a whole NUL-terminated string.
std::vector<std::uint32_t> Strings(const Image& img, const std::string& text);

// The value each register holds before the call at body[k], as Step leaves it
// from the start of the function, and the instruction that last wrote it
// since the call before.
struct CallSite {
    Regs regs;
    std::array<const Insn*, 16> writer{};
    std::map<std::int64_t, const Insn*> stack;  // [rsp + d] stores since the call before
};

std::vector<std::pair<std::size_t, CallSite>> Calls(const Insns& body);

bool LeaOf(const Insn* in, int reg, int base);

// The static a call takes in rcx and the static string it takes in rdx, where
// each was last set by a RIP-relative lea since the call before; 0 for
// either that was not.
std::pair<std::uint32_t, std::uint32_t> StaticArgs(const CallSite& site);

// The Setting named `name` = {vtable, value at +8, name at +0x10}, found as
// the image has it: a .data slot holding a pointer to its name, at +0x10 of
// an object whose first qword points into .rdata (the Fallout 4 and Skyrim
// exes on disk carry theirs so), or the object a call is handed in rcx with
// the name in rdx, its constructor (Starfield's exes, as they stand in the
// running game's memory, carry no name pointers in .data and build each
// setting so as they start). An object handed in rcx with any other string in
// rdx is a collection the name is looked up in, not the setting. Where both
// ways find it they must agree.
bool SettingObject(const Image& img, const Analysis& an, const std::string& name, std::uint32_t& object, Fail& fail);

// The functions that read the value of the setting named `name`.
bool SettingReaders(const Image& img, const Analysis& an, const std::string& name, std::set<std::uint32_t>& out, Fail& fail);

// The global a class's one instance is kept in: the one .data qword the
// functions that put the class's vtable in place (its constructor and
// destructor) store a register into, other than the register holding the
// vtable itself.
bool Singleton(const Image& img, const Analysis& an, const std::string& cls, std::uint32_t& out, Fail& fail);

// The code each slot of the vtable at `vtable` points at, up to the first
// that is not code.
std::vector<std::uint32_t> Virtuals(const Image& img, std::uint32_t vtable);

// Where a straight-line walk cannot follow: what the registers hold after it
// was not set by the instructions before it.
bool EndsBlock(const Insn& in);

bool IsIndirectCall(const Insn& in);

}  // namespace uht::creation::code
