// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

// A PE image of the backend's own architecture (32-bit in the x86 build,
// 64-bit in the x64 one) laid out in memory as the loader maps it: a module in
// the game, or a DLL a probe mapped as an image resource. Addresses are the
// image's own (base + RVA), as its code and data refer to each other.
namespace uht::source {

// An address in an image: 32 bits in the x86 build, 64 in the x64 one.
using Va = std::uintptr_t;

// `v` as 0x and its hex digits, for a message.
std::string Hex(Va v);

// Whether `size` bytes at `at` are committed, readable memory of this process.
bool Readable(const void* at, std::size_t size);

class Image {
public:
    // Throws when `mapped` does not hold a mapped PE image of this build's
    // architecture. An image the loader did not relocate (a probe's image
    // resource) is read at its preferred base, which is what its own pointers
    // assume.
    explicit Image(std::uintptr_t mapped, bool relocated = true);

    Va Base() const { return base_; }
    Va End() const { return base_ + size_; }
    // Where `va` is in this process.
    const void* Ptr(Va va) const { return reinterpret_cast<const void*>(va + shift_); }
    bool InImage(Va va, std::uint32_t bytes = 1) const;
    bool InCode(Va va) const;
    bool InWritable(Va va, std::uint32_t bytes) const;

    template <class T>
    T Read(Va va) const {
        return *static_cast<const T*>(Ptr(va));
    }

    // Every address in the mapped sections where `bytes` occur.
    std::vector<Va> FindAll(const void* bytes, std::size_t n) const;
    // The address of the NUL-terminated string `s`, or 0 when the image has
    // none; throws when it has more than one.
    Va String(const char* s) const;

    // The vtables of the class whose MSVC RTTI type name is `typeName`
    // (".?AVCViewRender@@"), complete-object ones only (offset 0).
    std::vector<Va> Vtables(const char* typeName) const;
    // Every vtable of the class, each with the offset of the base subobject it serves.
    struct Vtable {
        Va table;
        std::uint32_t offset;
    };
    std::vector<Vtable> AllVtables(const char* typeName) const;
    // A vtable's entries, up to the first that is not code, each taken
    // Through its thunk.
    std::vector<Va> Methods(Va vtable, std::size_t max = 256) const;

    // The function `va` names. An incrementally linked image (The Stanley
    // Parable's client.dll) sends every call and vtable entry through a table
    // of `jmp rel32` thunks, one after another 5 bytes apart; a jump into
    // code in a run of three or more such is followed to its target. Any
    // other address is returned as is.
    Va Through(Va va) const;

    // The targets in [lo, hi) of every E8 rel32 in the code sections, each
    // once and taken Through its thunk. Every 0xE8 byte is read as a call, so some targets are not
    // function entries; a caller keeps only the ones its walk accepts.
    std::vector<Va> CallTargets(Va lo, Va hi) const;

#ifdef _WIN64
    // The entry of the function whose code holds `va`, from the image's
    // exception directory (a chained entry's root); 0 when no function holds it.
    Va FunctionOf(Va va) const;
    // The start of the exception directory's entry holding `va`, one part of
    // a function the compiler split (FunctionOf gives its root); 0 when none.
    Va PartOf(Va va) const;
    // The functions whose code may refer to `target` RIP-relative: each holds
    // a disp32 that, read as the end of an instruction 4, 5 or 8 bytes on,
    // lands on it. A caller keeps the ones whose walk names it.
    std::vector<Va> FunctionsReferring(Va target) const;
#endif

private:
    struct Section {
        Va va;
        std::uint32_t size;
        bool code, writable;
    };
    Va base_ = 0;
    std::uint32_t size_ = 0;
    std::uintptr_t shift_ = 0;  // mapped address minus image address
    std::vector<Section> sections_;
#ifdef _WIN64
    struct Function {
        Va begin, end, root;
    };
    std::vector<Function> functions_;  // by begin
#endif
};

// What a walk of one function finds, following its branches from the entry
// to its returns and tail jumps, so it is meant for the plain MSVC functions
// discovery reads, not for every shape code can take.
struct Walk {
    std::set<Va> calls;                    // targets of direct calls
    std::set<std::uint32_t> thisCalls;     // vtable byte offsets of virtual calls on the function's own `this`
    std::set<std::uint16_t> returns;       // x86: bytes each return pops (0 for a plain ret); x64: {0} once it returns
    // 32-bit immediates and displacements, and in the x64 build the address
    // every RIP-relative operand names.
    std::set<Va> immediates;
    std::set<std::uint8_t> zeroByteTests;  // d of every cmp byte ptr [reg+d], 0 with an 8-bit d
    bool sinCos = false;                   // x86: an x87 fsin, fcos or fsincos
    // x64: the argument slots the function reads before writing them, one
    // past the highest of rcx (0), rdx (1), r8 (2), r9 (3) and the caller's
    // stack slots (4 on) it reads, so a method taking n integer arguments
    // after `this` reads n + 1. A lower bound: float arguments in xmm1 to
    // xmm3, and one handed on without being read, are not counted. 0 in the
    // x86 build, where `returns` tells.
    int slots = 0;
    Va end = 0;                            // address after the last instruction walked
};

// Throws when the code cannot be decoded within `limit` bytes.
Walk WalkFunction(const Image& image, Va entry, std::uint32_t limit = 0x10000);

// The walk, or nothing where the code does not decode. Classes inherit methods
// that reach code the walk cannot read; such a function is none of the ones
// discovery searches for, which its uniqueness checks still demand.
std::optional<Walk> TryWalk(const Image& image, Va entry, std::uint32_t limit);

// Whether every return `w` walked pops `bytes` (0: plain rets only).
inline bool Pops(const Walk& w, std::uint16_t bytes) { return w.returns.size() == 1 && *w.returns.begin() == bytes; }

// The arguments a method at `at` takes after `this`, as its code shows them:
// what its one return pops (x86) or the slots it reads (x64). -1 when the x86
// method returns more than one way. Throws as WalkFunction does.
int MethodArguments(const Image& image, Va at, std::uint32_t limit);

}  // namespace uht::source
