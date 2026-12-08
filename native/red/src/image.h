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

    // The bounds of the function `rva` is in, from the exception directory
    // (.pdata): its primary chunk, begin inclusive, end exclusive. {0, 0} when
    // no entry covers `rva`.
    std::pair<std::uint32_t, std::uint32_t> FunctionAt(std::uint32_t rva) const;

private:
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
    unsigned op = 0;  // 0x0F00 | op2 for two-byte opcodes
    std::uint8_t rep = 0;  // an F2 or F3 prefix (movsd, movss against movups)
    bool opsize = false;   // a 66 prefix
    bool modrm = false;
    int mod = 0, reg = 0, rm = 0;  // reg and rm with REX applied
    bool ripRelative = false;
    std::int32_t disp = 0;
    std::uint32_t target = 0;  // E8/E9/Jcc target, or a RIP-relative operand's address

    bool CallRel() const { return op == 0xE8; }
    // lea r64, [base + disp]: reg is the destination, rm the base.
    bool Lea() const { return op == 0x8D && modrm && mod != 3 && !ripRelative; }
    std::uint32_t Next() const { return at + len; }
};

Insn Decode(const Image& image, std::uint32_t rva);

// The function's own body, by its .pdata bounds, decoded straight through and
// stopping at a decoding error. Empty when none covers `entry` or `entry` is
// not where its entry starts.
std::vector<Insn> FunctionBody(const Image& image, std::uint32_t entry);

}  // namespace uht::red::image
