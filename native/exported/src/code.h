// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/memory/process_memory.h>

// What a module's code and RTTI say about things the export table does not
// name: the member a getter reads, the global a function loads, the object an
// exported constructor is run on, where an exported function is called from,
// a class's vtable, the member object a function calls into, where it copies
// a member to. Each is read from the shape of the instructions and from the
// compiler's own type records, never from a byte pattern copied out of a game.
// Each search that can find several answers returns all of them, so the
// caller can refuse anything but one.
namespace uht::exported::code {

// Which words of a 32-bit module can be pointers it was linked with: those its
// base relocations cover, or every word when it has none, as they then tell
// nothing. Its code and data hold plenty of four-byte values that are no
// pointer, and where it loads decides which address each one equals. On x64
// every word is taken as it reads: an eight-byte address is not met by chance.
class PointerWords {
public:
    PointerWords(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map);
    // Every word, as in a module with no relocations: for code that is not a
    // module's, such as a test's hand-made bytes.
    static PointerWords Any() { return PointerWords(); }
    bool At(std::uintptr_t at) const { return any_ || std::binary_search(sites_.begin(), sites_.end(), at); }

private:
    PointerWords() = default;
    bool any_ = true;
    std::vector<std::uintptr_t> sites_;  // sorted
};

// One instruction, as far as these readers need it: x64 in a 64-bit build,
// x86 in a 32-bit one (the backend is built for the game's architecture).
// VEX-encoded (AVX) instructions are decoded too: the engines this backend
// reads load their floats with vmovss. Register numbers are the same in both,
// eax to edi as rax to rdi.
struct Insn {
    std::size_t len = 0;
    bool error = false;
    bool vex = false;
    int map = 0;  // 0 one-byte opcodes, 1 0F, 2 0F38, 3 0F3A (VEX only: a legacy 0F38/0F3A reads as map 1, opcode 38/3A)
    std::uint8_t opcode = 0;
    int pp = 0;  // the mandatory prefix of an SSE or AVX form: 0 none, 1 66, 2 F3, 3 F2
    bool rexW = false;  // a 64-bit operand
    bool word = false;  // a pointer-sized operand: REX.W on x64, no 66 prefix on x86
    bool modrm = false;
    int mod = 0, reg = 0, rm = 0;  // reg and rm with their REX/VEX high bit
    int vvvv = -1;                 // VEX's extra register; -1 without VEX
    bool vexL = false;             // a 256-bit VEX form
    int opreg = -1;                // the register in the opcode's low bits (push, pop, xchg, mov r, imm, bswap)
    int base = -1, index = -1;  // -1 when absent
    int scale = 1;              // what index is multiplied by
    std::int64_t disp = 0;
    bool hasImm = false;
    std::uint64_t imm = 0;
    // The operand names a global by its address: RIP-relative on x64, an
    // absolute address (a disp32 with no base or index, or mov's moffs32)
    // on x86, except through fs: or gs:.
    bool ripRelative = false;
    std::uintptr_t ripTarget = 0;  // the address that operand names
    bool call = false, jump = false, conditional = false, ret = false;
    std::uintptr_t branchTarget = 0;  // a relative call's or jump's

    bool Memory() const { return modrm && mod != 3; }
};

Insn Decode(const cameraunlock::memory::Memory& mem, std::uintptr_t at);

// A module mapped in this process: its sections, and where its functions'
// code lies. x64 reads that from the unwind table. A 32-bit image has none, so
// there a function is the code reachable from its entry along every branch,
// ending at returns, indirect jumps and tail jumps (a jump to before the
// entry, out of the code, or to a strong entry).
//
// The entries are the module's exports and vtable slots, and the targets of
// its direct calls and the pointers into its code in its data where the code
// before them ends a function (a return or a jump, or two or more bytes of
// int3 or nop padding). Exports, vtable slots, the targets of two or more
// calls and the targets of calls decoded in a strong entry's code are strong:
// taken to start a function, so a walk stops where it runs into one. The
// others may be a label inside one (an SEH handler or filter the scope table
// points at).
//
// The function an address is in is the nearest entry before it whose code
// reaches it. When that entry is not strong and lies within an earlier
// entry's code, the earlier entry is, if its code reaches the address too,
// and none can be told if not.
class ModuleCode final : public cameraunlock::memory::CodeMap {
public:
    explicit ModuleCode(std::uintptr_t base);

    const cameraunlock::memory::ModuleMap& Map() const { return module_.Map(); }

    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override;
    std::uintptr_t RootOf(std::uintptr_t at) const override;
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override;

private:
    cameraunlock::memory::LoadedModule module_;
#if !defined(_WIN64)
    struct Reached {
        bool whole = false;          // every path ended, and every instruction on them decoded
        std::vector<cameraunlock::memory::Range> runs;     // its instructions, as runs of consecutive ones in address order
    };
    const Reached& From(std::uintptr_t entry) const;
    // The code reachable from `entry`, ending where it runs into or jumps to
    // a `strong` entry; adds the targets of its calls to `calls` when whole.
    static Reached Walk(const cameraunlock::memory::ModuleMap& map, std::uintptr_t entry, const std::vector<std::uintptr_t>& strong,
                        std::vector<std::uintptr_t>* calls);
    const std::vector<std::uintptr_t>& Entries() const;

    mutable std::mutex mutex_;
    mutable std::once_flag entriesOnce_;
    mutable std::vector<std::uintptr_t> entries_;  // sorted
    // Sorted: the exports, the vtable slots and the targets of two or more
    // direct calls among them, taken to start functions, where a lone pointer
    // from data or one call may be a label inside one.
    mutable std::vector<std::uintptr_t> strong_;
    mutable std::unordered_map<std::uintptr_t, std::unique_ptr<Reached>> reached_;
#endif
};

// Whether `in` may write general-purpose register `r` (0 rax to 15 r15), a
// call counting as a write of the registers it may clobber. Errs on yes: an
// instruction it does not know is taken to write every register.
bool MayWrite(const Insn& in, int r);

// The member a getter reads from `this`, as the offsets it follows: every one
// but the last is a pointer the getter loads and goes through, the last is the
// member's offset in the object it ends in. Throws when the function reads
// nothing through `this` before it branches or returns.
std::vector<std::int64_t> MemberChain(const cameraunlock::memory::Memory& mem, std::uintptr_t function);

// The address of the first RIP-relative operand in a function: the global it
// reads or writes. Throws when it has none before it branches or returns.
std::uintptr_t FirstGlobal(const cameraunlock::memory::Memory& mem, std::uintptr_t function);

// Direct calls (E8) and tail jumps (E9) to `target` from the module's code,
// each at an instruction boundary of the function that holds it.
struct CallSite {
    std::uintptr_t at = 0;        // the call or jump instruction
    bool jump = false;
    std::uintptr_t function = 0;  // the start of the function it is in; 0 in a leaf function
    Insn previous;                // the instruction before it, in the same function part; before a
                                  // jump, the one before the frame is taken down
    bool hasPrevious = false;
};
std::vector<CallSite> CallSites(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t target);

// Whether the function starting at `function` calls `target` directly.
bool Calls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function, std::uintptr_t target);

// Where the module's calls to the member function `read`, direct or through its import table, return
// to, for the calls after which the same function calls `write` on the same object: `this` came from
// one register for both. Throws in 32-bit code, whose calls it does not follow.
std::vector<std::uintptr_t> EasingReads(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map,
                                        const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t read, std::uintptr_t write);

// Where the module's calls to the member function `fn` return to, for the calls in functions that also
// call the member function `beside`. Throws in 32-bit code, as EasingReads does.
std::vector<std::uintptr_t> CallsBeside(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map,
                                        const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t fn, std::uintptr_t beside);

// The functions the function starting at `function` calls directly (E8), each
// once, in the order its parts' code first calls them. Throws when its code
// does not decode.
std::vector<std::uintptr_t> DirectCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function);

// The objects `ctor` is run on as `lea rcx, [rip+global]; call ctor`: a
// class's static instances.
std::vector<std::uintptr_t> ConstructedGlobals(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap,
                                               std::uintptr_t ctor);

// The MSVC RTTI class names of the object at `object` (its own first, then its
// bases), undecorated ("CActor"); empty when it has none that reads.
std::vector<std::string> ClassChain(const cameraunlock::memory::Memory& mem, std::uintptr_t object);

// ClassChain read once per vtable, for a hook that asks every frame: RTTI
// stays put while its module is loaded, and a hit checks that the vtable
// still points at the same locator. A chain that did not read whole is read
// again on the next ask. One per thread that asks.
class ClassChains {
public:
    const std::vector<std::string>& Of(const cameraunlock::memory::Memory& mem, std::uintptr_t object);

private:
    struct Read {
        std::uintptr_t locator = 0;
        std::vector<std::string> chain;
    };
    std::unordered_map<std::uintptr_t, Read> byVtable_;
    std::vector<std::string> uncached_;  // what Of hands back for a chain that did not read whole
};

// Whether any class in `chain` is one of `names`.
bool ChainHasAny(const std::vector<std::string>& chain, const std::vector<std::string>& names);

// Every place `text` is stored in the module's constant data as a
// NUL-terminated string.
std::vector<std::uintptr_t> Strings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& text);

// The instructions in the module's code that name `target` by its address
// (a RIP-relative operand on x64; an absolute operand or an immediate on
// x86), each with the function it is in: 0 for one in code no function's
// extent covers (a leaf function on x64). Throws when a function that may
// hold one does not decode.
struct CodeUse {
    std::uintptr_t at = 0;
    std::uintptr_t function = 0;
};
std::vector<CodeUse> Uses(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t target);

// The functions below read a whole function, every part the CodeMap gives
// for the one starting at `function`, and throw when it gives none or the
// code does not decode. `this` is rcx until something may write it, and
// the register `mov r, rcx` copies it into before the first branch, when
// nothing else in the function writes that register but the pops and stack
// loads that give it back its caller's value right before a return.

// The calls a function makes on a member object of its own: `lea rcx,
// [this + offset]`, or `add rcx, offset` while rcx is `this` (offset not 0),
// then a direct call, or a jump out of the function (a tail call), with rcx
// untouched.
struct MemberCall {
    std::int64_t offset = 0;
    std::uintptr_t target = 0;
};
std::vector<MemberCall> MemberCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function);

// What a function reads through `this` with an SSE or AVX instruction that
// loads a float (a move, a compare, a conversion or arithmetic) after the one
// instruction that loads the address of one of
// `targets` (a format string it prints the float with) and before the call
// that follows: the offsets read. Throws when no instruction or several load
// one of them, or when the function branches or returns before that call. On
// x86 an instruction counts as loading it only where `words` takes the four
// bytes that hold the address for a pointer.
std::vector<std::int64_t> ReadsAfter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, const PointerWords& words, std::uintptr_t function,
                                     const std::vector<std::uintptr_t>& targets);

// The masks of the bits of the global at `global` that a function in the
// module saves and then clears: a load of the global (mov r32, [global])
// shifted right by n soon after (shr r32, n), and in the same function a
// clear of that bit (and dword [global], ~(1 << n)). Each mask once, by the
// function's address. Uses in code with no function are passed over. Throws
// when a use, or an instruction after a load, does not decode.
std::vector<std::uint64_t> SavedThenClearedBits(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t global);

// The members of its own object a function calls virtual functions on: each
// offset n of `mov r, [this + n]`, then `mov v, [r]` and a call through
// `[v + slot]` (or a register loaded from there) with rcx holding that same
// member. Each offset once, in the order called.
std::vector<std::int64_t> VirtualCallMembers(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function);

// For each place the module's code loads one of `strings`, the number a
// registration call is handed with the name: the immediate of the first
// `mov r32, imm` (into any register but ecx and esp) that comes right before a
// direct call, after the load and before a label, a jump, a return or another
// load of one of them. Calls between with no such move before them (a string
// copy) are passed over. Each value once. Throws when a load is in no
// function, or no such move follows.
std::vector<std::uint64_t> ImmediatesBeforeCall(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap,
                                                const std::vector<std::uintptr_t>& strings);

// A getter that switches on the number it is passed (`cmp r, n; ja; jmp
// [r * pointer + table]` in its first instructions, r loaded from the stack
// with nothing added, or edx on x64) and returns a float of its object in
// each case: the offset from `this` (ecx, or the register it is copied to) of
// the first read through `this` in case `index`, which must load an x87 or
// SSE float. `codeAt` turns a table word into the address of code, or nothing
// when it names none. Throws when the shape is not that.
std::int64_t SwitchCaseFloat(const cameraunlock::memory::Memory& mem, std::uintptr_t function, std::uint64_t index,
                             const std::function<std::optional<std::uintptr_t>(std::uintptr_t word)>& codeAt);

// The displacements a function's calls and tail jumps through `[reg + d]`
// use: the vtable slots it calls, as byte offsets.
std::vector<std::int64_t> IndirectSlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function);

// The globals a function copies the three floats at `this + member` to: each
// address whose 12 bytes the function stores by RIP-relative stores of SSE or
// AVX lanes, or 32- and 64-bit general registers, it loaded from those floats
// in order, with no other RIP-relative store in the function overlapping them.
// Stores through other registers and in what it calls are not read.
std::vector<std::uintptr_t> CopyTargets(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function,
                                        std::int64_t member);

// The same for the members of its own object: each offset from `this` it
// copies the three floats at `this + member` to, with no other store through
// `this` overlapping them. Stores through a register that is not `this`, and
// what it calls, are not read.
std::vector<std::int64_t> MemberCopies(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function, std::int64_t member);

// The vtable RTTI gives the complete objects of class `klass` (qualified,
// "light" or "A::B") at `offset`: the one at offset 0, or the one of the base
// it holds there. Throws, naming what it found, when the module's RTTI has not
// exactly one.
std::uintptr_t ClassVtable(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass, std::int64_t offset = 0);

// Where the adjustor thunk at `at` goes: the function it jumps to after taking
// `adjust` off `this` (`sub rcx, adjust`, `add rcx, -adjust` or `lea rcx,
// [rcx - adjust]`, then `jmp`). Nothing when the code there is not that.
std::optional<std::uintptr_t> AdjustorTarget(const cameraunlock::memory::Memory& mem, std::uintptr_t at, std::int64_t adjust);

// How many vtables the complete objects of class `klass` hold: one shared
// with the bases at offset 0, and one for each other base with virtual
// functions. Throws when the module's RTTI does not name the class once.
std::size_t VtableCount(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass);

// The base the pointers in the module's constant data are against. On x64
// the headers name it: an image the memory manager rebases has the real base
// written there, and one mapped without relocations keeps the preferred one.
// A 32-bit image is rebased by the loader, which applies every relocation for
// where it lands but leaves the header's ImageBase as it was (Dead Island's
// game_x86_rwdi.dll, loaded at 0x0AC70000, still names 0x10000000), so there
// it is where the image is.
std::uintptr_t HeaderBase(const cameraunlock::memory::Memory& mem, std::uintptr_t base);

// A vtable's entries, up to the first that is not an address in the module's code.
std::vector<std::uintptr_t> VtableEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable);

// The entries of the module's import address table that the import
// directory fills with the function it imports by the decorated or C name
// `name`, from any DLL. Throws when the import directory does not read or
// imports no function by that name.
std::set<std::uintptr_t> ImportSlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name);

// The import thunks for `name` in the module's code: each `jmp [rip+slot]`
// (FF 25) whose slot is an entry of the module's import address table that
// the import directory fills with the function it imports by the decorated
// or C name `name`, from any DLL. Throws when the import directory does not
// read or imports no function by that name.
std::vector<std::uintptr_t> ImportThunks(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name);

// Where class `klass` holds its base class `base`, from RTTI. Throws when RTTI
// does not list `base` among its bases exactly once, or holds it virtually.
std::int64_t BaseOffset(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& klass, const std::string& base);

}  // namespace uht::exported::code
