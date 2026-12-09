// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The game's executable as its own headers describe it, read either where the
// loader put it (in the game) or from a copy mapped by the offline scan.
// Everything here is in RVAs, so the two read the same.
namespace uht::red::image {

struct Section {
    std::string name;
    std::uint32_t rva = 0, size = 0;
};

class Image {
public:
    // The image whose PE headers start at `at`, laid out as the loader lays it.
    // Throws when the headers are not a 64-bit PE.
    explicit Image(const std::uint8_t* at);

    const std::uint8_t* At(std::uint32_t rva) const { return base_ + rva; }
    std::uint32_t TimeDateStamp() const { return stamp_; }
    // Sections in header order: the address file's "0001:" is the first.
    const std::vector<Section>& Sections() const { return sections_; }
    bool InText(std::uint32_t rva) const { return rva >= text_.rva && rva < text_.rva + text_.size; }
    const Section& Text() const { return text_; }

    // The bounds of the function `rva` is in, from the exception directory
    // (.pdata): its primary chunk, begin inclusive, end exclusive. {0, 0} when
    // no entry covers `rva`.
    std::pair<std::uint32_t, std::uint32_t> FunctionAt(std::uint32_t rva) const;
    // Where the function that starts at `begin` ends: its primary chunk and
    // the chunks that follow it straight on and chain their unwind to it (the
    // compiler splits a function whose prologue it shrink-wraps). 0 when no
    // entry starts at `begin`.
    std::uint32_t FunctionEnd(std::uint32_t begin) const;
    // Where the function `rva` is in starts, following a chunk's chained
    // unwind back to its function's own entry. 0 when no entry covers `rva`.
    std::uint32_t FunctionStart(std::uint32_t rva) const;
    // Every chunk (begin, end) of the function that starts at `begin`, in
    // address order: its own and those whose unwind chains to it, wherever
    // the compiler put them.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> Chunks(std::uint32_t begin) const;

private:
    // The .pdata entry (begin, end, unwind info) that covers `rva`, or null.
    const std::uint32_t* EntryAt(std::uint32_t rva) const;

    const std::uint8_t* base_;
    std::uint32_t stamp_ = 0;
    std::vector<Section> sections_;
    Section text_;
    const std::uint32_t* pdata_ = nullptr;  // RUNTIME_FUNCTION triples
    std::size_t pdataCount_ = 0;
};

// One x64 instruction, as much of it as the recipes read.
struct Insn {
    std::uint32_t at = 0;
    unsigned len = 0;
    bool error = false;
    unsigned op = 0;  // 0x0F00 | op2 for two-byte opcodes, 0x0F3800 | op3 and 0x0F3A00 | op3 for three-byte
    std::uint8_t rep = 0;  // an F2 or F3 prefix (movsd, movss against movups)
    bool opsize = false;   // a 66 prefix
    bool lock = false;     // an F0 prefix
    bool wide = false;     // REX.W: a 64-bit operand
    bool modrm = false;
    int mod = 0, reg = 0, rm = 0;  // reg and rm with REX applied
    bool ripRelative = false;
    // A memory operand's base and index registers (-1 for none) and the index's scale.
    int base = -1, index = -1;
    unsigned scale = 1;
    std::int32_t disp = 0;
    std::uint64_t imm = 0;  // the immediate operand, zero-extended, when not a branch's
    std::uint32_t target = 0;  // E8/E9/Jcc target, or a RIP-relative operand's address

    bool CallRel() const { return op == 0xE8; }
    // lea r64, [base + disp]: reg is the destination, rm the base.
    bool Lea() const { return op == 0x8D && modrm && mod != 3 && !ripRelative; }
    std::uint32_t Next() const { return at + len; }
};

Insn Decode(const Image& image, std::uint32_t rva);
// Every direct call (E8 rel32) in .text whose target is `target`. Read by
// bytes, so a call is also found inside another instruction's bytes; callers
// check what they get.
std::vector<std::uint32_t> CallsTo(const Image& image, std::uint32_t target);
// The instruction at `code`, which lies at `rva`.
Insn Decode(const std::uint8_t* code, std::uint32_t rva);

// The function's own body, by its .pdata bounds (FunctionEnd), decoded straight through and
// stopping at a decoding error. Empty when none covers `entry` or `entry` is
// not where its entry starts.
std::vector<Insn> FunctionBody(const Image& image, std::uint32_t entry);

}  // namespace uht::red::image
