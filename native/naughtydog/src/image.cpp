// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace uht::nd::found {

using ::cameraunlock::memory::Insn;

Image::Image(const std::uint8_t* base, std::size_t size, std::uint64_t pointersAt) : base_(base), size_(size), pointersAt_(pointersAt) {
    if (size < sizeof(IMAGE_DOS_HEADER)) throw std::runtime_error("the image is too small for a PE header");
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || !Has(dos->e_lfanew, sizeof(IMAGE_NT_HEADERS64)))
        throw std::runtime_error("the image has no PE header");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
        throw std::runtime_error("the image is not a 64-bit PE file");
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        char name[9] = {};
        std::memcpy(name, s->Name, 8);
        const std::pair<std::uint32_t, std::uint32_t> range{s->VirtualAddress, s->VirtualAddress + s->Misc.VirtualSize};
        if (std::strcmp(name, ".text") == 0) text_ = range;
        else if (std::strcmp(name, ".rdata") == 0) rdata_ = range;
    }
    const IMAGE_DATA_DIRECTORY& ex = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    pdata_ = {ex.VirtualAddress, ex.VirtualAddress + ex.Size};
    if (text_.second <= text_.first || !Has(text_.first, text_.second - text_.first)) throw std::runtime_error("the image has no .text");
    if (rdata_.second <= rdata_.first || !Has(rdata_.first, rdata_.second - rdata_.first))
        throw std::runtime_error("the image has no .rdata");
    if (pdata_.second <= pdata_.first || !Has(pdata_.first, pdata_.second - pdata_.first))
        throw std::runtime_error("the image has no exception directory");
}

std::vector<std::uint32_t> Image::FindData(const void* bytes, std::size_t n) const {
    std::vector<std::uint32_t> out;
    for (const auto& [b, e] : {rdata_, text_}) {
        const std::uint8_t* from = base_ + b;
        const std::uint8_t* to = base_ + e;
        for (const std::uint8_t* p = from; p + n <= to;) {
            p = std::search(p, to, static_cast<const std::uint8_t*>(bytes), static_cast<const std::uint8_t*>(bytes) + n);
            if (p + n > to) break;
            out.push_back(static_cast<std::uint32_t>(p - base_));
            ++p;
        }
    }
    return out;
}

std::vector<std::uint32_t> Image::FindDword(std::uint32_t value) const {
    std::vector<std::uint32_t> out;
    for (std::uint32_t at = text_.first; at + 4 <= text_.second; ++at) {
        std::uint32_t v;
        std::memcpy(&v, base_ + at, 4);
        if (v == value) out.push_back(at);
    }
    return out;
}

std::vector<std::uint32_t> Image::RipRefs(std::uint32_t target) const {
    std::vector<std::uint32_t> out;
    for (const auto& r : RipRefsBetween(target, target + 1)) out.push_back(r.first);
    return out;
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> Image::RipRefsBetween(std::uint32_t begin, std::uint32_t end) const {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    // A RIP-relative operand's displacement is the last four bytes of the instruction, or is followed by an
    // immediate of up to four; every place a displacement could sit is tried, and the instruction decoded back
    // from it has to name a target in the range itself.
    for (std::uint32_t at = text_.first; at + 4 <= text_.second; ++at) {
        std::int32_t d;
        std::memcpy(&d, base_ + at, 4);
        const std::int64_t after = static_cast<std::int64_t>(at) + 4 + d;
        if (after + 4 < static_cast<std::int64_t>(begin) || after >= static_cast<std::int64_t>(end)) continue;
        for (std::uint32_t back = 2; back <= 10 && back <= at; ++back) {
            const auto i = Decode(at - back);
            if (i && i->IsRipRelative() && i->RipTarget() >= begin && i->RipTarget() < end && i->rva + i->len > at) {
                out.emplace_back(i->rva, static_cast<std::uint32_t>(i->RipTarget()));
                break;
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::uint32_t> Image::CallsTo(std::uint32_t target) const {
    std::vector<std::uint32_t> out;
    for (std::uint32_t at = text_.first; at + 5 <= text_.second; ++at) {
        if (base_[at] != 0xE8) continue;
        std::int32_t rel;
        std::memcpy(&rel, base_ + at + 1, 4);
        if (static_cast<std::int64_t>(at) + 5 + rel == target) out.push_back(at);
    }
    return out;
}

bool Image::PointedAt(std::uint32_t rva) const {
    const std::uint64_t pointer = pointersAt_ + rva;
    for (std::uint32_t at = rdata_.first; at + 8 <= rdata_.second; at += 8) {
        std::uint64_t v;
        std::memcpy(&v, base_ + at, 8);
        if (v == pointer) return true;
    }
    return false;
}

namespace {

const RUNTIME_FUNCTION* EntryOf(const std::uint8_t* base, std::pair<std::uint32_t, std::uint32_t> pdata, std::uint32_t rva) {
    const auto* first = reinterpret_cast<const RUNTIME_FUNCTION*>(base + pdata.first);
    const auto* last = first + (pdata.second - pdata.first) / sizeof(RUNTIME_FUNCTION);
    const auto* it = std::upper_bound(first, last, rva, [](std::uint32_t v, const RUNTIME_FUNCTION& f) { return v < f.BeginAddress; });
    if (it == first) return nullptr;
    --it;
    return rva < it->EndAddress ? it : nullptr;
}

}  // namespace

std::optional<std::pair<std::uint32_t, std::uint32_t>> Image::PartOf(std::uint32_t rva) const {
    const RUNTIME_FUNCTION* e = EntryOf(base_, pdata_, rva);
    if (!e) return std::nullopt;
    return std::make_pair(e->BeginAddress, e->EndAddress);
}

std::optional<std::uint32_t> Image::FunctionOf(std::uint32_t rva) const {
    const RUNTIME_FUNCTION* e = EntryOf(base_, pdata_, rva);
    if (!e) return std::nullopt;
    RUNTIME_FUNCTION f = *e;
    for (int depth = 0; depth < 32; ++depth) {
        if (!Has(f.UnwindData, 4)) return std::nullopt;
        const std::uint8_t* u = base_ + f.UnwindData;
        if (!((u[0] >> 3) & UNW_FLAG_CHAININFO)) return f.BeginAddress;
        const std::uint32_t at = f.UnwindData + 4 + ((u[2] + 1u) & ~1u) * 2;
        if (!Has(at, sizeof(RUNTIME_FUNCTION))) return std::nullopt;
        std::memcpy(&f, base_ + at, sizeof(f));
    }
    return std::nullopt;
}

std::optional<Insn> Image::Decode(std::uint32_t rva) const {
    if (rva < text_.first || rva >= text_.second) return std::nullopt;
    Insn i;
    if (!::cameraunlock::memory::DecodeX64(base_ + rva, text_.second - rva, rva, i)) return std::nullopt;
    return i;
}

std::vector<Insn> Image::DecodeRange(std::uint32_t begin, std::uint32_t end) const {
    std::vector<Insn> out;
    for (std::uint32_t at = begin; at < end;) {
        const auto i = Decode(at);
        if (!i) break;
        out.push_back(*i);
        at += i->len;
    }
    return out;
}

}  // namespace uht::nd::found
