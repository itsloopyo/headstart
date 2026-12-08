// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// What a 64-bit image's own code says about it: where its functions are (by
// its exception table, .pdata, whose chained entries tie a function's split-off
// parts to the function they belong to), who calls or jumps to what, and which
// instructions name an address RIP-relative. The image is read where it lies in
// this process, relocated to where it lies.
namespace uht::iw::x64 {

struct Range {
    std::uintptr_t begin = 0, end = 0;
    bool Holds(std::uintptr_t a) const { return a >= begin && a < end; }
};

struct Image {
    std::uintptr_t base = 0;
    Range text, rdata, data;
    // The exception directory: RUNTIME_FUNCTION entries, three RVAs each.
    Range pdata;
};

// The image whose PE headers are at `base`, by its .text, .rdata and .data
// sections and its exception directory. Throws when one of them is missing.
Image FromHeaders(std::uintptr_t base);

enum Reg { kRax = 0, kRcx, kRdx, kRbx, kRsp, kRbp, kRsi, kRdi, kR8, kR9, kR10, kR11, kR12, kR13, kR14, kR15 };

// One x64 instruction as far as the readers here need it, hde64's decoding
// with the register numbers of the encoding (REX bits folded in). An xmm
// register is numbered the same way in `reg` and `rm`.
struct Insn {
    static constexpr int kNone = -1;
    static constexpr int kRip = 16;

    std::uintptr_t at = 0;
    unsigned len = 0;
    bool error = false;
    std::uint8_t opcode = 0;   // the first opcode byte; 0x0F for a two-byte one
    std::uint8_t opcode2 = 0;  // the second, after 0x0F
    bool rexW = false, prefixF3 = false;
    bool modrm = false;
    int mod = 0, reg = 0, rm = 0;
    int base = kNone, index = kNone;
    std::int32_t disp = 0;
    bool hasImm = false;
    std::int64_t imm = 0;  // sign-extended where the encoding extends it
    // Where a call rel32 (E8) or a jmp rel32 or rel8 (E9, EB) goes.
    std::uintptr_t target = 0;

    bool Memory() const { return modrm && mod != 3; }
    // The address a RIP-relative memory operand names.
    std::optional<std::uintptr_t> Rip() const {
        if (!Memory() || base != kRip) return std::nullopt;
        return at + len + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(disp));
    }
    // [reg + disp] with no index.
    bool At(int r) const { return Memory() && base == r && index == kNone; }
    bool Call() const { return opcode == 0xE8; }
    bool Jmp() const { return opcode == 0xE9 || opcode == 0xEB; }
    bool Ret() const { return opcode == 0xC3 || opcode == 0xC2; }
    // F3 0F op: a scalar single (movss 10/11, mulss 59, divss 5E, ...).
    bool Scalar(std::uint8_t op) const { return opcode == 0x0F && opcode2 == op && prefixF3; }
    std::uintptr_t Next() const { return at + len; }
};

Insn Decode(std::uintptr_t at);

// An index over one image's code.
class Code {
public:
    // Only code the exception table names is indexed: a leaf function, which
    // has no entry, is in no search.
    explicit Code(const Image& image);

    const Image& image() const { return image_; }

    // The function `at` is in, by the exception table, followed through
    // chained entries to the function the part belongs to: its start, or 0.
    std::uintptr_t FunctionOf(std::uintptr_t at) const;
    // Whether a function (not a split-off part of one) starts at `at`.
    bool Starts(std::uintptr_t at) const;
    // A function's instructions, every part of it, each part in address order.
    std::vector<Insn> Body(std::uintptr_t function) const;
    // The first part of a function alone: its entry and what follows it.
    std::vector<Insn> Entry(std::uintptr_t function) const;
    // The instructions whose RIP-relative operand is `address`.
    std::vector<std::uintptr_t> Naming(std::uintptr_t address) const;
    // Where the NUL-terminated string `text` is in .rdata and .data.
    std::vector<std::uintptr_t> Strings(const std::string& text) const;
    // Every 8-aligned qword in .rdata and .data that holds `value`.
    std::vector<std::uintptr_t> PointersTo(std::uintptr_t value) const;

private:
    struct Part {
        std::uintptr_t begin = 0, end = 0, function = 0;
    };
    const Part* PartOf(std::uintptr_t at) const;

    Image image_;
    std::vector<Part> parts_;  // sorted by begin
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> names_;  // (address, site), sorted
};

std::uint64_t U64(std::uintptr_t at);
float F32(std::uintptr_t at);

}  // namespace uht::iw::x64
