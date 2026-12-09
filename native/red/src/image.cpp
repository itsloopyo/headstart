// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>

#include "hde64.h"

namespace uht::red::image {
namespace {
constexpr std::uint8_t kChainInfo = 0x4;  // UNW_FLAG_CHAININFO
}

Image::Image(const std::uint8_t* at) : base_(at) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(at);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("the image has no MZ header");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(at + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
        throw std::runtime_error("the image is not a 64-bit PE");
    stamp_ = nt->FileHeader.TimeDateStamp;
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        Section section;
        section.name.assign(reinterpret_cast<const char*>(s->Name), strnlen(reinterpret_cast<const char*>(s->Name), 8));
        section.rva = s->VirtualAddress;
        section.size = s->Misc.VirtualSize;
        if (section.name == ".text") text_ = section;
        sections_.push_back(section);
    }
    if (text_.size == 0) throw std::runtime_error("the image has no .text section");
    const IMAGE_DATA_DIRECTORY& ex = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (ex.VirtualAddress == 0 || ex.Size < 12) throw std::runtime_error("the image has no exception directory");
    pdata_ = reinterpret_cast<const std::uint32_t*>(at + ex.VirtualAddress);
    pdataCount_ = ex.Size / 12;
}

const std::uint32_t* Image::EntryAt(std::uint32_t rva) const {
    // Sorted by BeginAddress, which the loader relies on too.
    std::size_t lo = 0, hi = pdataCount_;
    while (lo < hi) {
        const std::size_t mid = (lo + hi) / 2;
        if (pdata_[mid * 3] <= rva) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return nullptr;
    const std::uint32_t* e = pdata_ + (lo - 1) * 3;
    return rva < e[1] ? e : nullptr;
}

std::pair<std::uint32_t, std::uint32_t> Image::FunctionAt(std::uint32_t rva) const {
    const std::uint32_t* e = EntryAt(rva);
    if (!e) return {0, 0};
    return {e[0], e[1]};
}

std::uint32_t Image::FunctionEnd(std::uint32_t begin) const {
    const std::uint32_t* e = EntryAt(begin);
    if (!e || e[0] != begin) return 0;
    for (;;) {
        const std::uint32_t* next = EntryAt(e[1]);
        // The unwind info's first byte: the version in the low three bits, the flags above.
        if (!next || next[0] != e[1] || ((base_[next[2]] >> 3) & kChainInfo) == 0 || FunctionStart(next[0]) != begin) return e[1];
        e = next;
    }
}

std::uint32_t Image::FunctionStart(std::uint32_t rva) const {
    const std::uint32_t* e = EntryAt(rva);
    for (int depth = 0; e && depth < 8; ++depth) {
        const std::uint8_t* info = base_ + e[2];
        if (((info[0] >> 3) & kChainInfo) == 0) return e[0];
        // The parent's RUNTIME_FUNCTION follows the unwind codes, which are
        // two bytes each and padded to an even count.
        const std::uint32_t codes = (info[2] + 1u) & ~1u;
        const auto* parent = reinterpret_cast<const std::uint32_t*>(info + 4 + codes * 2);
        e = EntryAt(parent[0]);
    }
    return 0;
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> Image::Chunks(std::uint32_t begin) const {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    for (std::size_t i = 0; i < pdataCount_; ++i) {
        const std::uint32_t* e = pdata_ + i * 3;
        if (e[0] == begin || (((base_[e[2]] >> 3) & kChainInfo) != 0 && FunctionStart(e[0]) == begin)) out.emplace_back(e[0], e[1]);
    }
    return out;
}

std::vector<std::uint32_t> CallsTo(const Image& image, std::uint32_t target) {
    const Section& text = image.Text();
    const std::uint8_t* code = image.At(text.rva);
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = 0; i + 5 <= text.size; ++i) {
        if (code[i] != 0xE8) continue;
        std::int32_t rel;
        std::memcpy(&rel, code + i + 1, sizeof rel);
        if (text.rva + i + 5 + rel == target) out.push_back(text.rva + i);
    }
    return out;
}

Insn Decode(const Image& image, std::uint32_t rva) { return Decode(image.At(rva), rva); }

namespace {

// hde64 has no three-byte opcodes (0F 38 xx, 0F 3A xx: dpps, pshufb and the
// rest of SSSE3 and SSE4), which the game's inlined vector maths is full of.
// They all take a ModRM operand, and 0F 3A an imm8 after it.
std::optional<Insn> ThreeByte(const std::uint8_t* code, std::uint32_t rva) {
    Insn in;
    in.at = rva;
    std::size_t i = 0;
    std::uint8_t rex = 0;
    for (; i < 4; ++i) {
        const std::uint8_t b = code[i];
        if (b == 0x66) in.opsize = true;
        else if (b == 0xF2 || b == 0xF3) in.rep = b;
        else break;
    }
    if ((code[i] & 0xF0) == 0x40) rex = code[i++];
    if (code[i] != 0x0F || (code[i + 1] != 0x38 && code[i + 1] != 0x3A)) return std::nullopt;
    const bool imm8 = code[i + 1] == 0x3A;
    in.op = 0x0F0000u | (static_cast<unsigned>(code[i + 1]) << 8) | code[i + 2];
    i += 3;
    const std::uint8_t modrm = code[i++];
    in.modrm = true;
    in.wide = (rex & 8) != 0;
    in.mod = modrm >> 6;
    in.reg = ((modrm >> 3) & 7) | ((rex & 4) << 1);
    const int rm = modrm & 7;
    in.rm = rm | ((rex & 1) << 3);
    std::size_t disp = in.mod == 1 ? 1 : in.mod == 2 ? 4 : 0;
    if (in.mod != 3) {
        if (rm == 4) {
            const std::uint8_t sib = code[i++];
            const int base = sib & 7, index = ((sib >> 3) & 7) | ((rex & 2) << 2);
            if (!(base == 5 && in.mod == 0)) in.base = base | ((rex & 1) << 3);
            else disp = 4;
            if (index != 4) in.index = index, in.scale = 1u << (sib >> 6);
        } else if (rm == 5 && in.mod == 0) {
            in.ripRelative = true;
            disp = 4;
        } else {
            in.base = in.rm;
        }
    }
    if (disp == 1) in.disp = static_cast<std::int8_t>(code[i]);
    else if (disp == 4) std::memcpy(&in.disp, code + i, 4);
    i += disp;
    if (imm8) in.imm = code[i++];
    in.len = static_cast<unsigned>(i);
    if (in.ripRelative) in.target = static_cast<std::uint32_t>(rva + in.len + in.disp);
    return in;
}

}  // namespace

Insn Decode(const std::uint8_t* code, std::uint32_t rva) {
    if (const auto three = ThreeByte(code, rva)) return *three;
    hde64s hs{};
    Insn in;
    in.at = rva;
    in.len = hde64_disasm(code, &hs);
    in.error = (hs.flags & F_ERROR) != 0 || in.len == 0;
    if (in.error) return in;
    in.op = hs.opcode == 0x0F ? 0x0F00u | hs.opcode2 : hs.opcode;
    in.rep = hs.p_rep;
    in.opsize = hs.p_66 != 0;
    in.lock = hs.p_lock != 0;
    in.wide = hs.rex_w != 0;
    in.modrm = (hs.flags & F_MODRM) != 0;
    in.mod = hs.modrm_mod;
    in.reg = hs.modrm_reg | (hs.rex_r << 3);
    in.rm = hs.modrm_rm | (hs.rex_b << 3);
    if (hs.flags & F_DISP32) in.disp = static_cast<std::int32_t>(hs.disp.disp32);
    else if (hs.flags & F_DISP8) in.disp = static_cast<std::int8_t>(hs.disp.disp8);
    in.ripRelative = in.modrm && in.mod == 0 && hs.modrm_rm == 5;
    if (in.modrm && in.mod != 3 && !in.ripRelative) {
        if (hs.modrm_rm == 4) {
            if (!(hs.sib_base == 5 && in.mod == 0)) in.base = hs.sib_base | (hs.rex_b << 3);
            const int index = hs.sib_index | (hs.rex_x << 3);
            if (index != 4) in.index = index, in.scale = 1u << hs.sib_scale;
        } else {
            in.base = in.rm;
        }
    }
    if (in.ripRelative) in.target = static_cast<std::uint32_t>(rva + in.len + in.disp);
    if (!(hs.flags & F_RELATIVE)) {
        if (hs.flags & F_IMM64) in.imm = hs.imm.imm64;
        else if (hs.flags & F_IMM32) in.imm = hs.imm.imm32;
        else if (hs.flags & F_IMM16) in.imm = hs.imm.imm16;
        else if (hs.flags & F_IMM8) in.imm = hs.imm.imm8;
    }
    if (hs.flags & F_RELATIVE) {
        std::int32_t rel = 0;
        if (hs.flags & F_IMM32) rel = static_cast<std::int32_t>(hs.imm.imm32);
        else if (hs.flags & F_IMM8) rel = static_cast<std::int8_t>(hs.imm.imm8);
        in.target = static_cast<std::uint32_t>(rva + in.len + rel);
    }
    return in;
}

std::vector<Insn> FunctionBody(const Image& image, std::uint32_t entry) {
    const std::uint32_t end = image.FunctionEnd(entry);
    std::vector<Insn> out;
    for (std::uint32_t at = entry; at < end;) {
        const Insn in = Decode(image, at);
        if (in.error) break;
        out.push_back(in);
        at = in.Next();
    }
    return out;
}

}  // namespace uht::red::image
