// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace uht::lionhead::code {

namespace {

std::intptr_t g_copyOffset = 0;

// MSVC's 32-bit RTTI: a TypeDescriptor {vtable of type_info, spare, name} and
// a CompleteObjectLocator {signature 0, offset, cdOffset, type, hierarchy},
// whose address sits in the slot just before its vtable.
constexpr std::uintptr_t kTypeDescriptorName = 8;
constexpr std::uintptr_t kLocatorOffset = 4;
constexpr std::uintptr_t kLocatorType = 12;
constexpr std::uintptr_t kLocatorSize = 20;

const IMAGE_NT_HEADERS32* NtHeaders(std::uintptr_t base) {
    const auto* dos = static_cast<const IMAGE_DOS_HEADER*>(Bytes(base));
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("the image has no MZ header");
    const auto* nt = static_cast<const IMAGE_NT_HEADERS32*>(Bytes(base + dos->e_lfanew));
    if (nt->Signature != IMAGE_NT_SIGNATURE) throw std::runtime_error("the image has no PE header");
    return nt;
}

}  // namespace

void SetCopyOffset(std::intptr_t offset) { g_copyOffset = offset; }
const void* Bytes(std::uintptr_t at) { return reinterpret_cast<const void*>(at + g_copyOffset); }

std::uint32_t U32(std::uintptr_t at) { return *static_cast<const std::uint32_t*>(Bytes(at)); }

Image FromHeaders(std::uintptr_t base) {
    const IMAGE_NT_HEADERS32* nt = NtHeaders(base);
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
    if (!cameraunlock::memory::DecodeX86(static_cast<const std::uint8_t*>(Bytes(at)), kLongest, static_cast<std::uint32_t>(at), in))
        return std::nullopt;
    return in;
}

Code::Code(const Image& image) : image_(image) {
    const std::uintptr_t size = image.text.end - image.text.begin;
    starts_.assign(size / 8 + 1, 0);
    for (std::uintptr_t at = image.text.begin; at < image.text.end;) {
        const std::optional<Insn> in = Decode(at);
        const std::uintptr_t o = at - image.text.begin;
        starts_[o / 8] |= static_cast<std::uint8_t>(1u << (o % 8));
        if (in && Call(*in) && image.text.Holds(in->target)) calls_.emplace_back(in->target, at);
        at += in ? in->len : cameraunlock::memory::LengthX86(static_cast<const std::uint8_t*>(Bytes(at)), kLongest);
    }
    std::sort(calls_.begin(), calls_.end());
    for (const auto& c : calls_)
        if (targets_.empty() || targets_.back() != c.first) targets_.push_back(c.first);

    // A virtual member may never be called directly, so the functions are the
    // call targets and every vtable's entries.
    functions_ = targets_;
    for (std::uintptr_t ref = image.rdata.begin; ref + 8 <= image.rdata.end; ref += 4) {
        const std::uintptr_t col = U32(ref);
        if (!image.rdata.Holds(col) || col + kLocatorSize > image.rdata.end || U32(col) != 0 || !image.data.Holds(U32(col + kLocatorType)))
            continue;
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

void Code::Sweep(std::size_t depth, const std::function<void(std::span<const Insn> window)>& visit) const {
    // The window is the tail of a buffer twice its depth, slid back to the
    // front only when the buffer fills, so each instruction is copied about
    // once rather than once per place it moves along the window.
    std::vector<Insn> buffer;
    buffer.reserve(2 * depth);
    for (std::uintptr_t at = image_.text.begin; at < image_.text.end;) {
        const std::optional<Insn> in = Decode(at);
        at += in ? in->len : cameraunlock::memory::LengthX86(static_cast<const std::uint8_t*>(Bytes(at)), kLongest);
        if (!in || Int3(*in)) {
            buffer.clear();
            continue;
        }
        if (buffer.size() == 2 * depth) buffer.erase(buffer.begin(), buffer.end() - (depth - 1));
        buffer.push_back(*in);
        const std::size_t n = (std::min)(buffer.size(), depth);
        visit(std::span<const Insn>(buffer).last(n));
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
    const auto* p = static_cast<const std::uint8_t*>(Bytes(image_.text.begin));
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
        if (!in || Int3(*in)) break;
        out.push_back(*in);
        at += in->len;
    }
    return out;
}

std::uintptr_t Code::Through(std::uintptr_t function) const {
    const std::optional<Insn> in = Decode(function);
    return in && in->opcode == 0xE9 ? in->target : function;
}

std::vector<std::uintptr_t> Code::Strings(const std::string& text) const {
    std::vector<std::uintptr_t> out;
    for (const Range& r : {image_.rdata, image_.data}) {
        const auto* p = static_cast<const char*>(Bytes(r.begin));
        const std::size_t n = text.size() + 1;
        for (std::uintptr_t o = 0; o + n <= r.end - r.begin; ++o)
            if (std::memcmp(p + o, text.c_str(), n) == 0 && (o == 0 || p[o - 1] == '\0')) out.push_back(r.begin + o);
    }
    return out;
}

std::uintptr_t Code::ImportSlot(const std::string& dll, const std::string& name) const {
    const std::uintptr_t base = image_.base;
    const IMAGE_DATA_DIRECTORY& dir = NtHeaders(base)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    for (auto* d = static_cast<const IMAGE_IMPORT_DESCRIPTOR*>(Bytes(base + dir.VirtualAddress)); d->Name; ++d) {
        if (_stricmp(static_cast<const char*>(Bytes(base + d->Name)), dll.c_str()) != 0) continue;
        // The names are read from the lookup table, which the loader leaves as
        // it is; the address table beside it is where the function ends up,
        // and holds addresses, not names, once loaded.
        if (!d->OriginalFirstThunk) throw std::runtime_error("the import of " + dll + " has no lookup table, so its names cannot be read");
        const std::uint32_t names = d->OriginalFirstThunk;
        for (std::uint32_t i = 0;; ++i) {
            const std::uint32_t entry = U32(base + names + 4 * i);
            if (!entry) break;
            if (entry & IMAGE_ORDINAL_FLAG32) continue;
            const auto* byName = static_cast<const IMAGE_IMPORT_BY_NAME*>(Bytes(base + entry));
            if (name == reinterpret_cast<const char*>(byName->Name)) return base + d->FirstThunk + 4 * i;
        }
    }
    return 0;
}

std::vector<std::uintptr_t> Code::TypeDescriptors(const std::string& typeName) const {
    std::vector<std::uintptr_t> out;
    const auto* p = static_cast<const char*>(Bytes(image_.data.begin));
    const std::size_t n = typeName.size() + 1;
    for (std::uintptr_t o = kTypeDescriptorName; o + n <= image_.data.end - image_.data.begin; o += 4)
        if (std::memcmp(p + o, typeName.c_str(), n) == 0) out.push_back(image_.data.begin + o - kTypeDescriptorName);
    return out;
}

std::vector<std::uintptr_t> Code::Vtables(const std::string& typeName) const {
    std::vector<std::uintptr_t> out;
    for (const std::uintptr_t type : TypeDescriptors(typeName)) {
        for (std::uintptr_t col = image_.rdata.begin; col + kLocatorSize <= image_.rdata.end; col += 4) {
            if (U32(col + kLocatorType) != type || U32(col) != 0 || U32(col + kLocatorOffset) != 0) continue;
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

bool Writes(const Insn& in, int r) {
    const bool twoByte = in.map == 1;
    const unsigned op = in.opcode, op2 = in.opcode2;
    // A byte operand's register 4 to 7 is ah to bh, part of eax to ebx.
    const bool byteOp = twoByte ? (op2 >= 0x90 && op2 <= 0x9F) || op2 == 0xB0 || op2 == 0xC0
                                : (op < 0x40 && (op & 7) <= 2 && !(op & 1)) || op == 0x80 || op == 0x82 || op == 0x86 || op == 0x88 ||
                                      op == 0x8A || op == 0xC0 || op == 0xC6 || op == 0xD0 || op == 0xD2 || op == 0xF6 || op == 0xFE;
    const auto names = [&](int field) { return byteOp ? r < 4 && (field & 3) == r : field == r; };
    const bool regR = in.has_modrm && names(in.reg);
    const bool rmR = in.has_modrm && in.mod == 3 && names(in.rm);
    if (twoByte) {
        if (op2 >= 0x90 && op2 <= 0x9F) return rmR;              // setcc
        if (op2 >= 0xC8 && op2 <= 0xCF) return int(op2 - 0xC8) == r;  // bswap
        if (op2 == 0xA2) return r <= kEbx;                         // cpuid
        if (op2 == 0x31) return r == kEax || r == kEdx;            // rdtsc
        if (op2 == 0xC7) return in.mod == 3 ? rmR : r == kEax || r == kEdx;  // rdrand / rdseed, cmpxchg8b
        if (op2 == 0xB0 || op2 == 0xB1) return rmR || r == kEax;  // cmpxchg
        if (op2 == 0xC0 || op2 == 0xC1) return regR || rmR;       // xadd
        // shld / shrd, bts / btr / btc (0F BA /5 to /7 with an immediate),
        // movd r/m32, mm or xmm.
        if (op2 == 0xA4 || op2 == 0xA5 || op2 == 0xAC || op2 == 0xAD || op2 == 0xAB || op2 == 0xB3 || op2 == 0xBB ||
            (op2 == 0xBA && in.reg >= 5) || op2 == 0x7E)
            return rmR;
        return regR && (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || op2 == 0xAF || (op2 >= 0x40 && op2 <= 0x4F) ||
                        op2 == 0xBC || op2 == 0xBD || op2 == 0xB8 || op2 == 0x2C || op2 == 0x2D || op2 == 0xC5 || op2 == 0x50 ||
                        op2 == 0xD7);
    }
    if (op == 0x58u + r || op == 0xB8u + r || op == 0x40u + r || op == 0x48u + r) return true;  // pop, mov r, imm32, inc, dec
    if (op >= 0x91 && op <= 0x97) return r == kEax || int(op - 0x90) == r;                     // xchg eax, r
    if (r < 4 && (op == 0xB0u + r || op == 0xB4u + r)) return true;                            // mov r8, imm8
    // The accumulator's own forms: add / or / adc / sbb / and / sub / xor al or
    // eax, imm (3C 3D are cmp), mov al or eax, moffs, cbw / cwde, lahf, xlat,
    // daa, das, aaa, aas, aam, aad. A8 and A9 are test al/eax, imm.
    if ((op < 0x3C && ((op & 7) == 4 || (op & 7) == 5)) || op == 0xA0 || op == 0xA1 || op == 0x98 || op == 0x9F || op == 0xD7 ||
        op == 0x27 || op == 0x2F || op == 0x37 || op == 0x3F || op == 0xD4 || op == 0xD5)
        return r == kEax;
    if (op == 0x99) return r == kEdx;                                   // cdq
    if (op == 0x61) return true;                                        // popad
    if (op == 0xC9 || op == 0xC8) return r == kEsp || r == kEbp;        // leave, enter
    if (op == 0xE8 || (op == 0xFF && (in.reg == 2 || in.reg == 3))) return r == kEax || r == kEcx || r == kEdx;  // a call's scratch
    if (op >= 0xE0 && op <= 0xE2) return r == kEcx;                    // loop; jecxz (E3) only reads it
    if (op == 0xF6 || op == 0xF7) {
        if (in.reg >= 4) return r == kEax || (op == 0xF7 && r == kEdx);  // mul, imul, div, idiv
        return rmR && in.reg >= 2;                                       // not, neg; test writes nothing
    }
    // The string ops: ecx (counted down by a rep, which is not decoded here),
    // esi for movs, cmps and lods, edi for movs, cmps, stos and scas, eax for
    // lods. A8 and A9 among them are test al/eax, imm.
    const bool movsCmps = op >= 0xA4 && op <= 0xA7, lods = op == 0xAC || op == 0xAD;
    const bool stosScas = op == 0xAA || op == 0xAB || op == 0xAE || op == 0xAF;
    if (movsCmps || lods || stosScas)
        return r == kEcx || (r == kEsi && (movsCmps || lods)) || (r == kEdi && (movsCmps || stosScas)) || (r == kEax && lods);
    switch (op) {
        case 0x8B: case 0x8A: case 0x8D: case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
        case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x69: case 0x6B: case 0xC4: case 0xC5:
            return regR;
        case 0x86: case 0x87: return regR || rmR;
        case 0x89: case 0x88: case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19: case 0x20:
        case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0xC6: case 0xC7: case 0x8C: case 0x8F:
        case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
            return rmR;
        case 0x80: case 0x81: case 0x82: case 0x83: return rmR && in.reg != 7;
        case 0xFE: case 0xFF: return rmR && in.reg <= 1;
        default: return false;
    }
}

}  // namespace uht::lionhead::code
