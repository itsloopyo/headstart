// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace uht::obscure::code {

std::uint32_t U32(std::uintptr_t at) { return *reinterpret_cast<const std::uint32_t*>(at); }

Image FromHeaders(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("the image has no MZ header");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) throw std::runtime_error("the image has no PE header");
    Image image;
    image.base = base;
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        char name[9] = {};
        std::memcpy(name, s->Name, 8);
        // What is mapped: the virtual size (raw data past it is not loaded).
        const std::uint32_t size = s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData;
        const Range r{base + s->VirtualAddress, base + s->VirtualAddress + size};
        if (std::strcmp(name, ".text") == 0) image.text = r;
        else if (std::strcmp(name, ".rdata") == 0) image.rdata = r;
        else if (std::strcmp(name, ".data") == 0) image.data = r;
    }
    if (!image.text.begin || !image.rdata.begin || !image.data.begin)
        throw std::runtime_error("the image lacks one of .text, .rdata and .data");
    return image;
}

namespace {

// An x86 instruction is at most 15 bytes long.
constexpr std::size_t kLongest = 15;

}  // namespace

std::optional<Insn> Decode(std::uintptr_t at) {
    Insn in;
    if (!cameraunlock::memory::DecodeX86(reinterpret_cast<const std::uint8_t*>(at), kLongest, static_cast<std::uint32_t>(at), in))
        return std::nullopt;
    return in;
}

std::uintptr_t After(std::uintptr_t at) {
    const std::optional<Insn> in = Decode(at);
    return at + (in ? in->len : cameraunlock::memory::LengthX86(reinterpret_cast<const std::uint8_t*>(at), kLongest));
}

Code::Code(const Image& image) : image_(image) {
    const std::uintptr_t size = image.text.end - image.text.begin;
    starts_.assign(size / 8 + 1, 0);
    for (std::uintptr_t at = image.text.begin; at < image.text.end;) {
        const std::optional<Insn> in = Decode(at);
        const std::uintptr_t o = at - image.text.begin;
        starts_[o / 8] |= static_cast<std::uint8_t>(1u << (o % 8));
        if (in && Call(*in) && image.text.Holds(in->target)) calls_.emplace_back(in->target, at);
        at += in ? in->len : cameraunlock::memory::LengthX86(reinterpret_cast<const std::uint8_t*>(at), kLongest);
    }
    std::sort(calls_.begin(), calls_.end());
    for (const auto& c : calls_)
        if (targets_.empty() || targets_.back() != c.first) targets_.push_back(c.first);

    // A virtual member may never be called directly, so the functions are the
    // call targets and every vtable's entries.
    functions_ = targets_;
    for (std::uintptr_t ref = image.rdata.begin; ref + 8 <= image.rdata.end; ref += 4) {
        const std::uintptr_t col = U32(ref);
        if (!image.rdata.Holds(col) || col + 20 > image.rdata.end || U32(col) != 0 || !image.data.Holds(U32(col + 12))) continue;
        for (const std::uintptr_t f : Entries(ref + 4))
            if (Starts(f)) functions_.push_back(f);
    }
    std::sort(functions_.begin(), functions_.end());
    functions_.erase(std::unique(functions_.begin(), functions_.end()), functions_.end());
}

bool Code::Starts(std::uintptr_t at) const {
    if (!image_.text.Holds(at)) return false;
    const std::uintptr_t o = at - image_.text.begin;
    return (starts_[o / 8] >> (o % 8)) & 1;
}

std::optional<Insn> Code::Previous(std::uintptr_t at) const {
    for (std::uintptr_t back = 1; back <= 15 && at - back >= image_.text.begin; ++back)
        if (Starts(at - back)) {
            const std::optional<Insn> in = Decode(at - back);
            if (in && Next(*in) == at) return in;
            break;
        }
    return std::nullopt;
}

std::vector<Insn> Code::Before(std::uintptr_t at, std::size_t n) const {
    std::vector<Insn> out;
    for (std::uintptr_t cur = at; out.size() < n;) {
        const std::optional<Insn> in = Previous(cur);
        if (!in) break;
        out.push_back(*in);
        cur = in->rva;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

void Code::Sweep(std::size_t depth, const std::function<void(const std::vector<Insn>& window)>& visit) const {
    std::vector<Insn> window;
    window.reserve(depth + 1);
    for (std::uintptr_t at = image_.text.begin; at < image_.text.end;) {
        const std::optional<Insn> in = Decode(at);
        at += in ? in->len : cameraunlock::memory::LengthX86(reinterpret_cast<const std::uint8_t*>(at), kLongest);
        if (!in || in->opcode == 0xCC) {
            window.clear();
            continue;
        }
        if (window.size() == depth) window.erase(window.begin());
        window.push_back(*in);
        visit(window);
    }
}

std::vector<std::uintptr_t> Code::CallsTo(std::uintptr_t target) const {
    std::vector<std::uintptr_t> out;
    for (auto it = std::lower_bound(calls_.begin(), calls_.end(), std::make_pair(target, std::uintptr_t{0}));
         it != calls_.end() && it->first == target; ++it)
        out.push_back(it->second);
    return out;
}

std::vector<std::uintptr_t> Code::Naming(std::uint32_t value) const {
    std::vector<std::uintptr_t> out;
    const auto* p = reinterpret_cast<const std::uint8_t*>(image_.text.begin);
    const std::uintptr_t size = image_.text.end - image_.text.begin;
    for (std::uintptr_t o = 1; o + 4 <= size; ++o) {
        if (std::memcmp(p + o, &value, 4) != 0) continue;
        const std::uintptr_t field = image_.text.begin + o;
        for (std::uintptr_t back = 1; back <= 11 && back <= o; ++back) {
            const std::uintptr_t start = field - back;
            if (!Starts(start)) continue;
            const std::optional<Insn> in = Decode(start);
            if (!in || Next(*in) < field + 4) continue;
            // Read as 32 bits, a narrower immediate sign-extends where the old
            // decoder zero-extended some; with the bytes equal to `value` and
            // ending the instruction, the two readings differ only for
            // 0xFFFFFFFF, which no caller names.
            const bool asImm = in->has_imm && static_cast<std::uint32_t>(in->imm) == value && Next(*in) == field + 4;
            const bool asDisp = in->has_disp && static_cast<std::uint32_t>(in->disp) == value;
            if (asImm || asDisp) {
                out.push_back(start);
                break;
            }
        }
    }
    return out;
}

std::uintptr_t Code::FunctionOf(std::uintptr_t at) const {
    auto it = std::upper_bound(functions_.begin(), functions_.end(), at);
    if (it == functions_.begin()) return 0;
    return *--it;
}

std::vector<Insn> Code::Body(std::uintptr_t start, std::size_t limit) const {
    std::vector<Insn> out;
    if (!image_.text.Holds(start)) return out;
    auto next = std::upper_bound(functions_.begin(), functions_.end(), start);
    const std::uintptr_t end = next == functions_.end() ? image_.text.end : *next;
    for (std::uintptr_t at = start; at < end && out.size() < limit;) {
        const std::optional<Insn> in = Decode(at);
        if (!in) break;
        if (in->opcode == 0xCC) break;
        out.push_back(*in);
        at += in->len;
    }
    return out;
}

std::uintptr_t Code::Through(std::uintptr_t function) const {
    if (!image_.text.Holds(function)) return function;
    const std::optional<Insn> in = Decode(function);
    return in && in->opcode == 0xE9 ? in->target : function;
}

std::vector<std::uintptr_t> Code::Strings(const std::string& text) const {
    std::vector<std::uintptr_t> out;
    for (const Range& r : {image_.rdata, image_.data}) {
        const auto* p = reinterpret_cast<const char*>(r.begin);
        const std::size_t n = text.size() + 1;
        for (std::uintptr_t o = 0; o + n <= r.end - r.begin; ++o)
            if (std::memcmp(p + o, text.c_str(), n) == 0 && (o == 0 || p[o - 1] == '\0')) out.push_back(r.begin + o);
    }
    return out;
}

std::vector<std::uintptr_t> Code::Vtables(const std::string& typeName) const {
    // TypeDescriptor {vtable of type_info, spare, name}; the 32-bit
    // CompleteObjectLocator {signature 0, offset, cdOffset, type, hierarchy};
    // the vtable follows a pointer to its locator.
    std::vector<std::uintptr_t> out;
    std::vector<std::uintptr_t> names;
    {
        const auto* p = reinterpret_cast<const char*>(image_.data.begin);
        const std::size_t n = typeName.size() + 1;
        for (std::uintptr_t o = 8; o + n <= image_.data.end - image_.data.begin; o += 4)
            if (std::memcmp(p + o, typeName.c_str(), n) == 0) names.push_back(image_.data.begin + o - 8);
    }
    for (const std::uintptr_t type : names) {
        for (std::uintptr_t col = image_.rdata.begin; col + 20 <= image_.rdata.end; col += 4) {
            if (U32(col + 12) != type || U32(col) != 0 || U32(col + 4) != 0) continue;
            for (std::uintptr_t ref = image_.rdata.begin; ref + 8 <= image_.rdata.end; ref += 4)
                if (U32(ref) == col && image_.text.Holds(U32(ref + 4))) out.push_back(ref + 4);
        }
    }
    return out;
}

std::vector<std::uintptr_t> Code::Entries(std::uintptr_t vtable) const {
    std::vector<std::uintptr_t> out;
    for (std::uintptr_t at = vtable; at + 4 <= image_.rdata.end && image_.text.Holds(U32(at)); at += 4) out.push_back(U32(at));
    return out;
}

}  // namespace uht::obscure::code
