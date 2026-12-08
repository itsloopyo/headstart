// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "hde/hde64.h"
#include <cameraunlock/memory/memory_view.h>

// The module's code and data as discovery reads them, and the x64 shapes its
// rules are written in.
namespace uht::cry {

// The int3 bytes each code section's copy carries past its end, so a read or
// a decode that starts inside the section stays in bounds.
inline constexpr std::size_t kCodePad = 16;

struct Code {
    cameraunlock::memory::Range range;
    std::vector<std::uint8_t> bytes;  // the section, then kCodePad int3 bytes
};

std::vector<Code> ReadCode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// The bytes at `at`, which is in a code section, `need` of them readable, at
// most kCodePad of those past the section's end; null when `at` is in none.
const std::uint8_t* At(const std::vector<Code>& code, std::uintptr_t at, std::size_t need);

inline std::uint32_t U32(const std::uint8_t* p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline std::int32_t I32(const std::uint8_t* p) { return static_cast<std::int32_t>(U32(p)); }

struct Insn {
    std::uintptr_t at = 0;
    hde64s h{};
};

// One instruction at `at`, read from `p`; false when `p` is null or the bytes
// are a form hde64 cannot be trusted with. It decodes no three-byte (0F 38,
// 0F 3A), VEX or EVEX form, nor lahf, sahf, ud2, tzcnt or lzcnt. It takes
// popcnt (F3 0F B8) to have no ModRM, psadbw and maskmovq (0F F6, 0F F7) with a
// reg field of 0 or 1 to carry an immediate, an address size prefix (67) to
// change how the operand is addressed, and an operand size prefix (66) to
// shorten the immediate of an instruction REX.W widens and the displacement of
// a near call or jump, so it would get their lengths wrong: those are refused
// here.
bool Decode(const std::uint8_t* p, std::uintptr_t at, Insn& out);

inline int RegField(const hde64s& h) { return h.modrm_reg | (h.rex_r << 3); }
inline int RmField(const hde64s& h) { return h.modrm_rm | (h.rex_b << 3); }
inline bool OneByte(const hde64s& h, std::uint8_t op) { return h.opcode == op; }
inline bool TwoByte(const hde64s& h, std::uint8_t op) { return h.opcode == 0x0F && h.opcode2 == op; }
// hde64 leaves its `rex` field unset; the flag says whether there was one.
inline bool HasRex(const hde64s& h) { return (h.flags & F_PREFIX_REX) != 0; }

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4, kR8 = 8;

// A 64-bit `mov reg, reg`: the destination and source registers.
std::optional<std::pair<int, int>> MovRegReg(const hde64s& h);

// The general registers an instruction writes, as a mask of register numbers.
// A byte register named without a REX prefix (ah, ch, dh, bh) counts as both
// the number it is encoded as and the register it is part of. A call's
// spoiling of the volatile registers is left to the caller. Only what Decode
// accepts reaches here.
std::uint32_t Writes(const hde64s& h);

// Drops from `regs`, a set or map keyed by register number, every register `h` writes.
template <class Regs>
void EraseWritten(Regs& regs, const hde64s& h) {
    const std::uint32_t written = Writes(h);
    for (int r = 0; r < 16; ++r)
        if ((written >> r) & 1) regs.erase(r);
}

bool EndsStraightLine(const hde64s& h);

// The general registers a call does not keep: rax, rcx, rdx and r8 to r11.
inline constexpr int kVolatileRegs[] = {0, 1, 2, 8, 9, 10, 11};

// Drops them from `regs`, a set or map keyed by register number.
template <class Regs>
void KillVolatile(Regs& regs) {
    for (const int r : kVolatileRegs) regs.erase(r);
}

// The key with the most votes (the lowest of those tied), its count and the
// count of the runner-up, for a rule that takes a winner only by a clear
// margin.
template <class Key>
struct Tally {
    Key best{};
    int most = 0;
    int next = 0;
};

template <class Key>
Tally<Key> Count(const std::map<Key, int>& votes) {
    Tally<Key> t;
    for (const auto& [key, count] : votes) {
        if (count > t.most) {
            t.next = t.most;
            t.most = count;
            t.best = key;
        } else if (count > t.next) {
            t.next = count;
        }
    }
    return t;
}

// The target of a direct call or jump with a rel32.
inline std::uintptr_t RelTarget(const Insn& i) {
    return i.at + i.h.len + static_cast<std::int64_t>(static_cast<std::int32_t>(i.h.imm.imm32));
}

// The address a RIP-relative operand names, or nothing when it has none.
std::optional<std::uintptr_t> RipTarget(const Insn& i);

// The target of a direct jump or branch (jmp, jcc, loop, jrcxz), or nothing
// when the instruction is none.
std::optional<std::uintptr_t> JumpTarget(const Insn& i);

// The bytes a plain store into memory writes (mov, and the SSE stores), or
// nothing for any other instruction.
std::optional<std::int32_t> StoreWidth(const hde64s& h);

// Where code takes the address of `at` with a RIP-relative lea, as the lea's address.
std::vector<std::uintptr_t> LeasOf(const std::vector<Code>& code, std::uintptr_t at);

// The functions the unwind table knows that take the address of `at` that way.
std::set<std::uintptr_t> FunctionsTaking(const std::vector<Code>& code, const cameraunlock::memory::CodeMap& map, std::uintptr_t at);

// The same for each of `targets` in one pass over the code; every target has an entry.
std::map<std::uintptr_t, std::vector<std::uintptr_t>> LeasOf(const std::vector<Code>& code,
                                                             const std::set<std::uintptr_t>& targets);

std::string Hex(std::uintptr_t v);

struct MemRef {
    int base = -1;
    std::int32_t disp = 0;
};

// The memory operand of a ModRM instruction addressed off one register plus a
// displacement, with no index and not RIP-relative.
std::optional<MemRef> BaseDisp(const hde64s& h);

inline bool Is(const std::optional<MemRef>& m, int base, std::int32_t disp) {
    return m && m->base == base && m->disp == disp;
}

// A function's instructions, part by part, decoded straight through; nothing
// when any of it does not decode.
std::optional<std::vector<Insn>> Listing(const std::vector<Code>& code, const cameraunlock::memory::CodeMap& map, std::uintptr_t root);

// Every place each of `patterns` starts in `ranges`, in the order asked.
std::vector<std::vector<std::uintptr_t>> Find(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges,
                                              const std::vector<std::string_view>& patterns);

// Every place a NUL-terminated string equal to `text`, preceded by a NUL,
// starts in the module's constant data, for each text asked for.
std::map<std::string, std::vector<std::uintptr_t>> Strings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                                           const std::vector<std::string>& texts);

// Where in the module's constant data each of `targets` is held as a qword.
std::map<std::uintptr_t, std::vector<std::uintptr_t>> QwordsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                                               const std::set<std::uintptr_t>& targets);

// The primary vtable of the class MSVC's RTTI names `decorated` (".?AV<name>@@"
// without the prefix and suffix, so `CCharInstance` or
// `C_ActorShootingExpansion@entitymodule@wh`), or 0 with `why` set when there
// is not exactly one type descriptor, complete object locator at offset 0, or
// vtable that refers to it.
std::uintptr_t RttiVtable(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& decorated, std::string& why);

// Every vtable of that class, the primary one and those of its other bases,
// or none with `why` set when a complete object locator is not referred to by
// exactly one vtable.
std::vector<std::uintptr_t> RttiVtables(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& decorated,
                                        std::string& why);

// Every vtable in the module that carries RTTI.
std::vector<std::uintptr_t> AllRttiVtables(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// The entries of a vtable, up to the first that does not point at code.
std::vector<std::uintptr_t> VtableEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable);

// What discovery reads a game module through.
struct Module {
    const cameraunlock::memory::Memory& mem;
    const cameraunlock::memory::ModuleMap& module;
    const cameraunlock::memory::CodeMap& map;
    const std::vector<Code>& code;
    std::uintptr_t base() const { return module.base; }
};

// Instructions decoded straight on from `at`, at most `count`, stopping
// before the first that does not decode.
std::vector<Insn> Straight(const Module& m, std::uintptr_t at, int count);

// `mov reg, [base+disp]`, 64-bit.
bool LoadsFrom(const hde64s& h, int reg, int base, std::int32_t disp);

// The instructions of the function holding `at`, as the unwind table splits
// it: none when the table knows no function there, nothing at all when the
// function does not decode.
std::optional<std::vector<Insn>> FunctionOf(const Module& m, std::uintptr_t at);

bool In(const std::vector<cameraunlock::memory::Range>& ranges, std::uintptr_t at);

inline bool IndirectCall(const hde64s& h) { return OneByte(h, 0xFF) && h.modrm_reg == 2; }

// What a general register holds at a point in a function, in terms of the
// function's entry: an argument register as it came in, the address of a
// module global or the pointer stored in one, a stack slot's address or a
// constant, and at most one step on from there: plus a displacement (Add) or
// the pointer at that displacement (Load).
struct Sym {
    enum class Root : std::uint8_t { Unknown, Arg, Global, GlobalLoad, Stack, Imm };
    enum class Step : std::uint8_t { None, Add, Load };
    Root root = Root::Unknown;
    Step step = Step::None;
    std::int64_t of = 0;  // the argument register, the global, the stack displacement or the constant
    std::int32_t disp = 0;

    bool operator==(const Sym&) const = default;
    bool Known() const { return root != Root::Unknown; }
    Sym Plus(std::int32_t d) const;
    Sym At(std::int32_t d) const;
};

inline Sym ArgSym(int reg) { return {Sym::Root::Arg, Sym::Step::None, reg, 0}; }

using Regs = std::array<Sym, 16>;

// rcx, rdx, r8 and r9 as they came in, and nothing else known.
Regs EntryRegs();

struct Walked {
    Insn insn;
    Regs before;
};

// `part` decoded straight through, each instruction with the registers as they
// stand before it, starting from `entry`; nothing when any of it does not
// decode. A call, a ret or a jump forgets the registers calls do not keep: code
// after a ret or jump is reached by a branch from elsewhere. The restores of
// kept registers just before a ret or a jump out of the part are not followed,
// so code after them sees what the body left there.
std::optional<std::vector<Walked>> Walk(const std::vector<Code>& code, cameraunlock::memory::Range part, const Regs& entry);

// Every E8 call and E9 jump to `target`, as the instruction's address.
std::vector<std::uintptr_t> CallsTo(const std::vector<Code>& code, std::uintptr_t target);

// Every instruction with a RIP-relative operand naming `target`, the longest
// decode that ends where the operand's displacement does.
std::vector<Insn> RipRefs(const std::vector<Code>& code, std::uintptr_t target);

}  // namespace uht::cry
