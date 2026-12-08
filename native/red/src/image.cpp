// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image.h"

#include <Windows.h>

#include <algorithm>
#include <stdexcept>

#include "hde64.h"

namespace uht::red::image {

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

std::pair<std::uint32_t, std::uint32_t> Image::FunctionAt(std::uint32_t rva) const {
    // Sorted by BeginAddress, which the loader relies on too.
    std::size_t lo = 0, hi = pdataCount_;
    while (lo < hi) {
        const std::size_t mid = (lo + hi) / 2;
        if (pdata_[mid * 3] <= rva) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return {0, 0};
    const std::uint32_t* e = pdata_ + (lo - 1) * 3;
    if (rva >= e[1]) return {0, 0};
    return {e[0], e[1]};
}

Insn Decode(const Image& image, std::uint32_t rva) {
    hde64s hs{};
    Insn in;
    in.at = rva;
    in.len = hde64_disasm(image.At(rva), &hs);
    in.error = (hs.flags & F_ERROR) != 0 || in.len == 0;
    if (in.error) return in;
    in.op = hs.opcode == 0x0F ? 0x0F00u | hs.opcode2 : hs.opcode;
    in.rep = hs.p_rep;
    in.opsize = hs.p_66 != 0;
    in.modrm = (hs.flags & F_MODRM) != 0;
    in.mod = hs.modrm_mod;
    in.reg = hs.modrm_reg | (hs.rex_r << 3);
    in.rm = hs.modrm_rm | (hs.rex_b << 3);
    if (hs.flags & F_DISP32) in.disp = static_cast<std::int32_t>(hs.disp.disp32);
    else if (hs.flags & F_DISP8) in.disp = static_cast<std::int8_t>(hs.disp.disp8);
    in.ripRelative = in.modrm && in.mod == 0 && hs.modrm_rm == 5;
    if (in.ripRelative) in.target = static_cast<std::uint32_t>(rva + in.len + in.disp);
    if (hs.flags & F_RELATIVE) {
        std::int32_t rel = 0;
        if (hs.flags & F_IMM32) rel = static_cast<std::int32_t>(hs.imm.imm32);
        else if (hs.flags & F_IMM8) rel = static_cast<std::int8_t>(hs.imm.imm8);
        in.target = static_cast<std::uint32_t>(rva + in.len + rel);
    }
    return in;
}

std::vector<Insn> FunctionBody(const Image& image, std::uint32_t entry) {
    const auto [begin, end] = image.FunctionAt(entry);
    if (begin != entry) return {};
    std::vector<Insn> out;
    for (std::uint32_t at = begin; at < end;) {
        const Insn in = Decode(image, at);
        if (in.error) break;
        out.push_back(in);
        at = in.Next();
    }
    return out;
}

}  // namespace uht::red::image
