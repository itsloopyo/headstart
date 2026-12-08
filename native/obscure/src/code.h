// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/x86_decode.h>

// What a 32-bit image's own code and RTTI say about it: where each instruction
// starts, who calls what, which instructions name a value, a class's vtable.
// The image is read where it lies in this process; absolute addresses in its
// code are taken as they stand, so it has to be relocated to where it lies.
namespace uht::obscure::code {

struct Range {
    std::uintptr_t begin = 0, end = 0;
    bool Holds(std::uintptr_t a) const { return a >= begin && a < end; }
};

struct Image {
    std::uintptr_t base = 0;
    Range text, rdata, data;
};

// The image whose PE headers are at `base`, by its .text, .rdata and .data
// sections. Throws when one of them is missing.
Image FromHeaders(std::uintptr_t base);

// The instructions are core's 32-bit decoding, read where the image lies.
using cameraunlock::memory::Insn;

inline std::uintptr_t Next(const Insn& in) { return in.rva + in.len; }
inline bool Call(const Insn& in) { return in.opcode == 0xE8; }
inline bool Ret(const Insn& in) { return in.opcode == 0xC3 || in.opcode == 0xC2; }
// A call through a register (FF /2 with mod 3).
inline bool CallRegister(const Insn& in) { return in.opcode == 0xFF && in.reg == 2 && in.mod == 3; }

enum Reg { kEax = 0, kEcx, kEdx, kEbx, kEsp, kEbp, kEsi, kEdi };

// The instruction at `at`; nothing where the decoder refuses its bytes.
std::optional<Insn> Decode(std::uintptr_t at);
// Where the next instruction starts as the index walks: past the one at `at`,
// or past the bytes hde32 lengths there when the decoder refuses them.
std::uintptr_t After(std::uintptr_t at);

// An index over one image's code.
class Code {
public:
    explicit Code(const Image& image);

    const Image& image() const { return image_; }

    bool Starts(std::uintptr_t at) const;
    // The instruction before the one at `at`; nothing when none that decodes starts in the 15 bytes before it.
    std::optional<Insn> Previous(std::uintptr_t at) const;
    // The `n` instructions before the one at `at`, nearest last; fewer when the code runs out.
    std::vector<Insn> Before(std::uintptr_t at, std::size_t n) const;
    // Every instruction in .text, in order, with the ones before it: `window`
    // holds up to `depth` of them, the current one last.
    void Sweep(std::size_t depth, const std::function<void(const std::vector<Insn>& window)>& visit) const;
    // The direct calls (E8) to `target`, by the address of each call.
    std::vector<std::uintptr_t> CallsTo(std::uintptr_t target) const;
    // Every address some direct call goes to.
    const std::vector<std::uintptr_t>& CallTargets() const { return targets_; }
    // The instructions whose immediate or displacement is `value`.
    std::vector<std::uintptr_t> Naming(std::uint32_t value) const;
    // The start of the function `at` is in: the nearest address at or before
    // it that a direct call or a vtable goes to. 0 when none.
    std::uintptr_t FunctionOf(std::uintptr_t at) const;
    // A function's instructions in address order, from `start` to its first
    // run of int3 padding, the next function, or `limit` of them. None for a
    // start outside .text.
    std::vector<Insn> Body(std::uintptr_t start, std::size_t limit = 4000) const;
    // A jmp thunk followed to where it goes; anything else as it is.
    std::uintptr_t Through(std::uintptr_t function) const;
    // Every vtable of the class with this RTTI type name (".?AVName@@") for
    // its complete object (offset 0).
    std::vector<std::uintptr_t> Vtables(const std::string& typeName) const;
    // A vtable's entries while they point into .text.
    std::vector<std::uintptr_t> Entries(std::uintptr_t vtable) const;
    // Where the NUL-terminated string `text` is in .rdata and .data.
    std::vector<std::uintptr_t> Strings(const std::string& text) const;

private:
    Image image_;
    std::vector<std::uint8_t> starts_;  // a bit per byte of .text
    std::vector<std::uintptr_t> targets_;  // sorted, unique
    std::vector<std::uintptr_t> functions_;  // call targets and vtable entries, sorted, unique
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> calls_;  // (target, site), sorted
};

std::uint32_t U32(std::uintptr_t at);

}  // namespace uht::obscure::code
