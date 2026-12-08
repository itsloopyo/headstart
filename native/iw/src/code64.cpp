// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code64.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

extern "C" {
#include <hde64.h>
}

namespace uht::iw::x64 {
namespace {

// UNWIND_INFO's flags (the top five bits of its first byte): a chained entry
// names, after its unwind codes, the RUNTIME_FUNCTION of what it continues.
constexpr std::uint8_t kChainInfo = 0x4;
// A chain longer than this is not one the compiler made.
constexpr int kMaxChain = 32;

}  // namespace

std::uint64_t U64(std::uintptr_t at) { return *reinterpret_cast<const std::uint64_t*>(at); }
float F32(std::uintptr_t at) {
    float f;
    std::memcpy(&f, reinterpret_cast<const void*>(at), sizeof f);
    return f;
}

Image FromHeaders(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("the image has no MZ header");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        throw std::runtime_error("the image has no 64-bit PE header");
    Image image;
    image.base = base;
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        char name[9] = {};
        std::memcpy(name, s->Name, 8);
        const std::uint32_t size = s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData;
        const Range r{base + s->VirtualAddress, base + s->VirtualAddress + size};
        if (std::strcmp(name, ".text") == 0) image.text = r;
        else if (std::strcmp(name, ".rdata") == 0) image.rdata = r;
        else if (std::strcmp(name, ".data") == 0) image.data = r;
    }
    const IMAGE_DATA_DIRECTORY& ex = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    image.pdata = {base + ex.VirtualAddress, base + ex.VirtualAddress + ex.Size};
    if (!image.text.begin || !image.rdata.begin || !image.data.begin) throw std::runtime_error("the image lacks one of .text, .rdata and .data");
    if (!ex.VirtualAddress || !ex.Size) throw std::runtime_error("the image has no exception table");
    return image;
}

Insn Decode(std::uintptr_t at) {
    hde64s h{};
    Insn in;
    in.at = at;
    in.len = hde64_disasm(reinterpret_cast<const void*>(at), &h);
    if (h.flags & F_ERROR || in.len == 0) {
        in.error = true;
        in.len = (std::max)(in.len, 1u);
        return in;
    }
    in.opcode = h.opcode;
    in.opcode2 = h.opcode2;
    in.rexW = h.rex_w != 0;
    in.prefixF3 = h.p_rep == 0xF3;
    if (h.flags & F_MODRM) {
        in.modrm = true;
        in.mod = h.modrm_mod;
        in.reg = h.modrm_reg | (h.rex_r << 3);
        in.rm = h.modrm_rm | (h.rex_b << 3);
        if (in.mod != 3) {
            if (h.modrm_rm == 4) {
                if (!(h.sib_base == 5 && in.mod == 0)) in.base = h.sib_base | (h.rex_b << 3);
                const int index = h.sib_index | (h.rex_x << 3);
                if (index != 4) in.index = index;
            } else if (h.modrm_rm == 5 && in.mod == 0) {
                in.base = Insn::kRip;
            } else {
                in.base = in.rm;
            }
            if (h.flags & F_DISP8) in.disp = static_cast<std::int8_t>(h.disp.disp8);
            else if (h.flags & F_DISP32) in.disp = static_cast<std::int32_t>(h.disp.disp32);
        }
    } else if ((in.opcode >= 0x50 && in.opcode <= 0x5F) || (in.opcode >= 0xB8 && in.opcode <= 0xBF)) {
        in.reg = (in.opcode & 7) | (h.rex_b << 3);
    }
    if (h.flags & F_RELATIVE) {
        const std::int32_t rel = h.flags & F_IMM8 ? static_cast<std::int8_t>(h.imm.imm8) : static_cast<std::int32_t>(h.imm.imm32);
        in.target = at + in.len + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(rel));
    } else if (h.flags & F_IMM64) {
        in.hasImm = true;
        in.imm = static_cast<std::int64_t>(h.imm.imm64);
    } else if (h.flags & F_IMM32) {
        in.hasImm = true;
        in.imm = static_cast<std::int32_t>(h.imm.imm32);
    } else if (h.flags & F_IMM16) {
        in.hasImm = true;
        in.imm = h.imm.imm16;
    } else if (h.flags & F_IMM8) {
        in.hasImm = true;
        in.imm = static_cast<std::int8_t>(h.imm.imm8);
    }
    return in;
}

Code::Code(const Image& image) : image_(image) {
    const auto* table = reinterpret_cast<const RUNTIME_FUNCTION*>(image.pdata.begin);
    const std::size_t count = (image.pdata.end - image.pdata.begin) / sizeof(RUNTIME_FUNCTION);
    for (std::size_t i = 0; i < count; ++i) {
        const RUNTIME_FUNCTION& f = table[i];
        if (!f.BeginAddress || f.EndAddress <= f.BeginAddress) continue;
        // Followed to the entry that chains to nothing: the function this part is of.
        const RUNTIME_FUNCTION* head = &f;
        for (int depth = 0;; ++depth) {
            if (depth == kMaxChain) throw std::runtime_error("an exception table entry chains further than any compiler does");
            // Bit 0 marks an entry that points at another RUNTIME_FUNCTION rather than unwind info.
            if (head->UnwindData & 1) throw std::runtime_error("an exception table entry is indirect, which this index does not follow");
            const std::uintptr_t info = image.base + head->UnwindData;
            if (!(*reinterpret_cast<const std::uint8_t*>(info) >> 3 & kChainInfo)) break;
            const std::uint8_t codes = *reinterpret_cast<const std::uint8_t*>(info + 2);
            head = reinterpret_cast<const RUNTIME_FUNCTION*>(info + 4 + ((codes + 1u) & ~1u) * 2);
        }
        parts_.push_back({image.base + f.BeginAddress, image.base + f.EndAddress, image.base + head->BeginAddress});
    }
    std::sort(parts_.begin(), parts_.end(), [](const Part& a, const Part& b) { return a.begin < b.begin; });
    for (const Part& p : parts_)
        for (std::uintptr_t at = p.begin; at < p.end;) {
            const Insn in = Decode(at);
            if (!in.error)
                if (const auto a = in.Rip()) names_.emplace_back(*a, at);
            at += in.len;
        }
    std::sort(names_.begin(), names_.end());
}

const Code::Part* Code::PartOf(std::uintptr_t at) const {
    auto it = std::upper_bound(parts_.begin(), parts_.end(), at, [](std::uintptr_t a, const Part& p) { return a < p.begin; });
    if (it == parts_.begin()) return nullptr;
    --it;
    return at < it->end ? &*it : nullptr;
}

std::uintptr_t Code::FunctionOf(std::uintptr_t at) const {
    const Part* p = PartOf(at);
    return p ? p->function : 0;
}

bool Code::Starts(std::uintptr_t at) const {
    const Part* p = PartOf(at);
    return p && p->begin == at && p->function == at;
}

std::vector<Insn> Code::Entry(std::uintptr_t function) const {
    std::vector<Insn> out;
    const Part* p = PartOf(function);
    if (!p || p->begin != function) return out;
    for (std::uintptr_t at = p->begin; at < p->end;) {
        out.push_back(Decode(at));
        at += out.back().len;
    }
    return out;
}

std::vector<Insn> Code::Body(std::uintptr_t function) const {
    std::vector<Insn> out;
    for (const Part& p : parts_) {
        if (p.function != function) continue;
        for (std::uintptr_t at = p.begin; at < p.end;) {
            out.push_back(Decode(at));
            at += out.back().len;
        }
    }
    return out;
}

namespace {
std::vector<std::uintptr_t> Sites(const std::vector<std::pair<std::uintptr_t, std::uintptr_t>>& v, std::uintptr_t target) {
    std::vector<std::uintptr_t> out;
    for (auto it = std::lower_bound(v.begin(), v.end(), std::make_pair(target, std::uintptr_t{0})); it != v.end() && it->first == target; ++it)
        out.push_back(it->second);
    return out;
}
}  // namespace

std::vector<std::uintptr_t> Code::Naming(std::uintptr_t address) const { return Sites(names_, address); }

std::vector<std::uintptr_t> Code::Strings(const std::string& text) const {
    std::vector<std::uintptr_t> out;
    for (const Range& r : {image_.rdata, image_.data}) {
        const auto* p = reinterpret_cast<const char*>(r.begin);
        const std::size_t n = text.size(), size = r.end - r.begin;
        for (std::size_t o = 1; o + n + 1 <= size; ++o)
            if (p[o - 1] == '\0' && p[o + n] == '\0' && std::memcmp(p + o, text.data(), n) == 0) out.push_back(r.begin + o);
    }
    return out;
}

std::vector<std::uintptr_t> Code::PointersTo(std::uintptr_t value) const {
    std::vector<std::uintptr_t> out;
    for (const Range& r : {image_.rdata, image_.data})
        for (std::uintptr_t at = (r.begin + 7) & ~std::uintptr_t{7}; at + 8 <= r.end; at += 8)
            if (U64(at) == value) out.push_back(at);
    return out;
}

}  // namespace uht::iw::x64
