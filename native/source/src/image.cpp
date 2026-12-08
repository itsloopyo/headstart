// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

#ifndef _WIN64
#include <hde/hde32.h>
#endif

namespace uht::source {

std::string Hex(Va v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

bool Readable(const void* at, std::size_t size) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(at, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const auto end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return reinterpret_cast<std::uintptr_t>(at) + size <= end;
}

std::optional<Walk> TryWalk(const Image& image, Va entry, std::uint32_t limit) {
    try {
        return WalkFunction(image, entry, limit);
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

namespace {

#ifdef _WIN64
using NtHeaders = IMAGE_NT_HEADERS64;
constexpr WORD kMachine = IMAGE_FILE_MACHINE_AMD64;
constexpr const char* kArchitecture = "64-bit";
#else
using NtHeaders = IMAGE_NT_HEADERS32;
constexpr WORD kMachine = IMAGE_FILE_MACHINE_I386;
constexpr const char* kArchitecture = "32-bit";
#endif

}  // namespace

Image::Image(std::uintptr_t mapped, bool relocated) {
    const std::uintptr_t base = mapped;
    if (base == 0) throw std::invalid_argument("no image");
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::invalid_argument("no MZ header at " + Hex(base));
    const auto* nt = reinterpret_cast<const NtHeaders*>(base + static_cast<std::uintptr_t>(dos->e_lfanew));
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != kMachine)
        throw std::invalid_argument("the image at " + Hex(base) + " is not a " + kArchitecture + " PE");
    base_ = relocated ? base : static_cast<Va>(nt->OptionalHeader.ImageBase);
    shift_ = base - base_;
    size_ = nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        const std::uint32_t size = s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData;
        sections_.push_back({base_ + s->VirtualAddress, size, (s->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0,
                             (s->Characteristics & IMAGE_SCN_MEM_WRITE) != 0});
    }
#ifdef _WIN64
    // RUNTIME_FUNCTION {begin, end, unwind info} RVAs. An entry whose unwind
    // info is chained (UNW_FLAG_CHAININFO) is a piece of the function its
    // chain ends at.
    const IMAGE_DATA_DIRECTORY& pdata = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    const auto* fn = static_cast<const RUNTIME_FUNCTION*>(Ptr(base_ + pdata.VirtualAddress));
    const std::size_t count = pdata.Size / sizeof(RUNTIME_FUNCTION);
    functions_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        DWORD root = fn[i].BeginAddress, unwind = fn[i].UnwindData;
        for (int depth = 0; depth < 32; ++depth) {
            const auto* info = static_cast<const std::uint8_t*>(Ptr(base_ + unwind));
            if (!((info[0] >> 3) & UNW_FLAG_CHAININFO)) break;
            const std::uint8_t codes = info[2];
            const auto* chained = reinterpret_cast<const RUNTIME_FUNCTION*>(info + 4 + 2 * ((codes + 1) & ~1));
            root = chained->BeginAddress;
            unwind = chained->UnwindData;
        }
        functions_.push_back({base_ + fn[i].BeginAddress, base_ + fn[i].EndAddress, base_ + root});
    }
    std::sort(functions_.begin(), functions_.end(), [](const Function& a, const Function& b) { return a.begin < b.begin; });
#endif
}

bool Image::InImage(Va va, std::uint32_t bytes) const {
    for (const Section& s : sections_)
        if (va >= s.va && bytes <= s.size && va - s.va <= s.size - bytes) return true;
    return false;
}

bool Image::InCode(Va va) const {
    for (const Section& s : sections_)
        if (s.code && va >= s.va && va - s.va < s.size) return true;
    return false;
}

bool Image::InWritable(Va va, std::uint32_t bytes) const {
    for (const Section& s : sections_)
        if (s.writable && va >= s.va && bytes <= s.size && va - s.va <= s.size - bytes) return true;
    return false;
}

std::vector<Va> Image::FindAll(const void* bytes, std::size_t n) const {
    std::vector<Va> out;
    const auto* needle = static_cast<const std::uint8_t*>(bytes);
    for (const Section& s : sections_) {
        if (s.size < n) continue;
        const auto* begin = static_cast<const std::uint8_t*>(Ptr(s.va));
        const auto* last = begin + (s.size - n);
        for (const std::uint8_t* p = begin; p <= last; ++p) {
            p = static_cast<const std::uint8_t*>(std::memchr(p, needle[0], static_cast<std::size_t>(last - p) + 1));
            if (!p) break;
            if (std::memcmp(p, needle, n) == 0) out.push_back(reinterpret_cast<std::uintptr_t>(p) - shift_);
        }
    }
    return out;
}

std::vector<Va> Image::CallTargets(Va lo, Va hi) const {
    std::set<Va> out;
    for (const Section& s : sections_) {
        if (!s.code || s.size < 5) continue;
        const auto* begin = static_cast<const std::uint8_t*>(Ptr(s.va));
        const auto* last = begin + (s.size - 5);
        for (const std::uint8_t* p = begin; p <= last; ++p) {
            p = static_cast<const std::uint8_t*>(std::memchr(p, 0xE8, static_cast<std::size_t>(last - p) + 1));
            if (!p) break;
            std::int32_t rel;
            std::memcpy(&rel, p + 1, sizeof(rel));
            const Va at = reinterpret_cast<std::uintptr_t>(p) - shift_;
            const Va target = Through(at + 5 + static_cast<Va>(static_cast<std::intptr_t>(rel)));
            if (target >= lo && target < hi) out.insert(target);
        }
    }
    return {out.begin(), out.end()};
}

Va Image::String(const char* s) const {
    const std::vector<Va> hits = FindAll(s, std::strlen(s) + 1);
    // A hit preceded by a printable byte can be the tail of a longer string,
    // unless it starts on the 4-byte boundary MSVC places literals on: Portal
    // 2's "TraceRay" follows a constant whose last byte prints.
    std::vector<Va> whole;
    for (Va va : hits) {
        const std::uint8_t before = InImage(va - 1) ? Read<std::uint8_t>(va - 1) : 0;
        if (before < 0x20 || before > 0x7E || va % 4 == 0) whole.push_back(va);
    }
    if (whole.size() > 1) throw std::runtime_error(std::string("the string \"") + s + "\" occurs " + std::to_string(whole.size()) + " times");
    return whole.empty() ? 0 : whole[0];
}

std::vector<Image::Vtable> Image::AllVtables(const char* typeName) const {
    std::vector<Vtable> out;
#ifdef _WIN64
    // x64 RTTI refers by RVA: TypeDescriptor {vftable, spare, name} (pointers
    // 8 bytes), CompleteObjectLocator {signature 1, offset, cdOffset, type
    // RVA, hierarchy RVA, self RVA}, and the vftable is preceded by a
    // pointer to its locator.
    for (Va name : FindAll(typeName, std::strlen(typeName) + 1)) {
        const auto type = static_cast<std::uint32_t>(name - 16 - base_);
        for (Va ref : FindAll(&type, sizeof(type))) {
            const Va locator = ref - 12;
            if (!InImage(locator, 24) || Read<std::uint32_t>(locator) != 1 || Read<std::uint32_t>(locator + 20) != locator - base_) continue;
            for (Va slot : FindAll(&locator, sizeof(locator))) {
                const Va table = slot + 8;
                if (InImage(table, 8) && InCode(Read<Va>(table))) out.push_back({table, Read<std::uint32_t>(locator + 4)});
            }
        }
    }
#else
    // x86 RTTI holds absolute addresses: TypeDescriptor {vftable, spare, name},
    // CompleteObjectLocator {signature 0, offset, cdOffset, type, hierarchy},
    // and the vftable is preceded by a pointer to its locator.
    for (Va name : FindAll(typeName, std::strlen(typeName) + 1)) {
        const Va type = name - 8;
        for (Va ref : FindAll(&type, sizeof(type))) {
            const Va locator = ref - 12;
            if (!InImage(locator, 20) || Read<std::uint32_t>(locator) != 0) continue;
            for (Va slot : FindAll(&locator, sizeof(locator))) {
                const Va table = slot + 4;
                if (InImage(table, 4) && InCode(Read<Va>(table))) out.push_back({table, Read<std::uint32_t>(locator + 4)});
            }
        }
    }
#endif
    return out;
}

std::vector<Va> Image::Vtables(const char* typeName) const {
    std::vector<Va> out;
    for (const Vtable& v : AllVtables(typeName))
        if (v.offset == 0) out.push_back(v.table);
    return out;
}

std::vector<Va> Image::Methods(Va vtable, std::size_t max) const {
    std::vector<Va> out;
    for (Va at = vtable; out.size() < max && InImage(at, sizeof(Va)); at += sizeof(Va)) {
        const Va fn = Read<Va>(at);
        if (!InCode(fn)) break;
        out.push_back(Through(fn));
    }
    return out;
}

Va Image::Through(Va va) const {
    const auto target = [this](Va at) -> Va {
        if (!InCode(at) || !InImage(at, 5) || Read<std::uint8_t>(at) != 0xE9) return 0;
        const Va to = at + 5 + static_cast<Va>(static_cast<std::intptr_t>(Read<std::int32_t>(at + 1)));
        return InCode(to) ? to : 0;
    };
    const Va to = target(va);
    if (!to) return va;
    // Three thunks in a row, this one among them: a function's tail jump
    // beside another is two at most.
    const bool before = target(va - 5) != 0, after = target(va + 5) != 0;
    const bool run = (before && after) || (before && target(va - 10)) || (after && target(va + 10));
    return run ? to : va;
}

#ifdef _WIN64
Va Image::FunctionOf(Va va) const {
    const auto it = std::upper_bound(functions_.begin(), functions_.end(), va, [](Va v, const Function& f) { return v < f.begin; });
    if (it == functions_.begin()) return 0;
    const Function& f = *(it - 1);
    return va < f.end ? f.root : 0;
}

Va Image::PartOf(Va va) const {
    const auto it = std::upper_bound(functions_.begin(), functions_.end(), va, [](Va v, const Function& f) { return v < f.begin; });
    if (it == functions_.begin()) return 0;
    const Function& f = *(it - 1);
    return va < f.end ? f.begin : 0;
}

std::vector<Va> Image::FunctionsReferring(Va target) const {
    std::set<Va> out;
    for (const Section& s : sections_) {
        if (!s.code || s.size < 4) continue;
        const auto* begin = static_cast<const std::uint8_t*>(Ptr(s.va));
        for (std::uint32_t i = 0; i + 4 <= s.size; ++i) {
            std::int32_t disp;
            std::memcpy(&disp, begin + i, sizeof(disp));
            const Va at = s.va + i;
            for (const std::uint32_t tail : {4u, 5u, 8u})
                if (at + tail + static_cast<Va>(static_cast<std::intptr_t>(disp)) == target)
                    if (const Va f = FunctionOf(at)) out.insert(f);
        }
    }
    return {out.begin(), out.end()};
}
#endif

#ifndef _WIN64
namespace {

// What a register or a frame slot is known to hold, as far as finding the
// calls a method makes on its own object needs: `this`, its vtable, or one of
// its vtable's entries. A value the walk loses track of becomes Unknown, which
// only costs a call it does not see. Frame is the stack pointer, whatever is
// done to it (an aligned frame's prologue ands it), and ebp once it is set
// from it: only then is [ebp+d] a frame slot. Code built
// without frame pointers (Vampire: The Masquerade - Bloodlines' client.dll)
// keeps `this` in ebp and calls through [ebp].
struct Tag {
    enum Kind : std::uint8_t { Unknown, This, Vtable, Entry, Frame } kind = Unknown;
    std::uint32_t slot = 0;  // Entry: the byte offset into the vtable
};

enum Reg { Eax, Ecx, Edx, Ebx, Esp, Ebp, Esi, Edi };

struct State {
    Tag reg[8];
    std::map<std::int32_t, Tag> frame;  // by displacement from ebp
};

struct Operand {
    bool memory = false;
    int base = -1;  // memory: the base register, or -1 for an absolute or indexed address
    std::int32_t disp = 0;
};

Operand RmOperand(const hde32s& h) {
    Operand o;
    if (h.modrm_mod == 3) return o;
    o.memory = true;
    if (h.modrm_rm == 4 || (h.modrm_mod == 0 && h.modrm_rm == 5)) return o;
    o.base = h.modrm_rm;
    o.disp = h.modrm_mod == 1   ? static_cast<std::int8_t>(h.disp.disp8)
             : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                                : 0;
    return o;
}

Tag Load(const State& s, const Operand& o) {
    if (o.base == Ebp && s.reg[Ebp].kind == Tag::Frame) {
        const auto it = s.frame.find(o.disp);
        return it == s.frame.end() ? Tag{} : it->second;
    }
    if (o.base < 0) return {};
    const Tag& b = s.reg[o.base];
    if (b.kind == Tag::This && o.disp == 0) return {Tag::Vtable};
    if (b.kind == Tag::Vtable && o.disp >= 0) return {Tag::Entry, static_cast<std::uint32_t>(o.disp)};
    return {};
}

// The r/m operand is written: a register or a frame slot takes `value`.
void WriteRm(State& s, const hde32s& h, Tag value = {}) {
    const Operand o = RmOperand(h);
    if (!o.memory) s.reg[h.modrm_rm] = value;
    else if (o.base == Ebp && s.reg[Ebp].kind == Tag::Frame) s.frame[o.disp] = value;
}

// Two-byte opcodes whose reg field names an XMM or MMX register, so the only
// general register or frame slot they can write is a stored r/m operand.
bool VectorOnly(std::uint8_t op2) {
    return (op2 >= 0x10 && op2 <= 0x17) || (op2 >= 0x28 && op2 <= 0x2B) || op2 == 0x2E || op2 == 0x2F ||
           (op2 >= 0x51 && op2 <= 0x7D) || op2 == 0x7F || op2 == 0xC2 || op2 == 0xC6 || (op2 >= 0xD0 && op2 != 0xD7) ||
           op2 == 0x18 || op2 == 0x1F;
}

bool VectorStore(std::uint8_t op2) {
    return op2 == 0x11 || op2 == 0x13 || op2 == 0x17 || op2 == 0x29 || op2 == 0x2B || op2 == 0x7F || op2 == 0xD6 || op2 == 0xE7;
}

// Steps `s` over one instruction that is not a call, a return or a jump.
void Step(State& s, const hde32s& h) {
    const std::uint8_t op = h.opcode;
    const bool modrm = (h.flags & F_MODRM) != 0;
    if (op == 0x0F) {
        if (VectorOnly(h.opcode2)) {
            if (VectorStore(h.opcode2) && RmOperand(h).memory) WriteRm(s, h);
            return;
        }
        if (modrm) {
            s.reg[h.modrm_reg] = {};
            WriteRm(s, h);
        } else {
            s.reg[Eax] = s.reg[Ecx] = s.reg[Edx] = s.reg[Ebx] = {};  // cpuid, rdtsc and the like
        }
        return;
    }
    if (op == 0x8B) {
        s.reg[h.modrm_reg] = h.modrm_mod == 3 ? s.reg[h.modrm_rm] : Load(s, RmOperand(h));
        return;
    }
    if (op == 0x89) {
        WriteRm(s, h, s.reg[h.modrm_reg]);
        return;
    }
    // Groups whose reg field extends the opcode: only r/m can be written.
    if ((op >= 0x80 && op <= 0x83) || op == 0xC0 || op == 0xC1 || (op >= 0xD0 && op <= 0xD3) || op == 0xC6 || op == 0xC7 ||
        op == 0x8F || op == 0xFE || op == 0xFF || op == 0xF6 || op == 0xF7) {
        const bool readOnly = ((op >= 0x80 && op <= 0x83) && h.modrm_reg == 7) || ((op == 0xF6 || op == 0xF7) && h.modrm_reg <= 1) ||
                              ((op == 0xFE || op == 0xFF) && h.modrm_reg >= 2);
        if ((op == 0xF6 || op == 0xF7) && h.modrm_reg >= 4) s.reg[Eax] = s.reg[Edx] = {};
        if (!readOnly) WriteRm(s, h);
        return;
    }
    if (op >= 0xD8 && op <= 0xDF) {
        if (RmOperand(h).memory) WriteRm(s, h);
        if (op == 0xDF) s.reg[Eax] = {};
        return;
    }
    if (modrm) {
        if ((op >= 0x38 && op <= 0x3B) || op == 0x84 || op == 0x85) return;
        if (op == 0x86 || op == 0x87) {
            s.reg[h.modrm_reg] = {};
            WriteRm(s, h);
        } else if (op < 0x40 || op == 0x88 || op == 0x8A) {
            if (op & 2) s.reg[h.modrm_reg] = {};
            else WriteRm(s, h);
        } else if (op == 0x8D && h.modrm_reg == Ebp && h.modrm_rm == 4 && h.modrm_mod != 3 && h.sib_base == Esp &&
                   h.sib_index == 4) {
            s.reg[Ebp] = {Tag::Frame};  // lea ebp, [esp+d]: a frame pointer set below the frame's top
        } else {
            s.reg[h.modrm_reg] = {};  // lea, imul and the rest with a register result
            WriteRm(s, h);
        }
        return;
    }
    if ((op >= 0x40 && op <= 0x4F) || (op >= 0x58 && op <= 0x5F) || (op >= 0xB8 && op <= 0xBF)) s.reg[op & 7] = {};
    else if (op >= 0xB0 && op <= 0xB7) s.reg[op & 3] = {};  // mov r8, imm8: B4..B7 are ah, ch, dh, bh
    else if (op >= 0x91 && op <= 0x97) s.reg[Eax] = s.reg[op & 7] = {};
    else if (op >= 0xA4 && op <= 0xA7) s.reg[Ecx] = s.reg[Esi] = s.reg[Edi] = {};  // movs, cmps
    else if (op == 0xAA || op == 0xAB || op == 0xAE || op == 0xAF) s.reg[Ecx] = s.reg[Edi] = {};  // stos, scas
    else if (op == 0xAC || op == 0xAD) s.reg[Eax] = s.reg[Ecx] = s.reg[Esi] = {};  // lods
    else if (op == 0x99) s.reg[Edx] = {};
    else if (op == 0x98 || op == 0xA0 || op == 0xA1 || (op < 0x3C && ((op & 7) == 4 || (op & 7) == 5))) s.reg[Eax] = {};
}

}  // namespace

Walk WalkFunction(const Image& image, Va entry, std::uint32_t limit) {
    entry = image.Through(entry);
    Walk w;
    State start;
    start.reg[Ecx] = {Tag::This};
    start.reg[Esp] = {Tag::Frame};
    std::vector<std::pair<std::uint32_t, State>> todo{{entry, start}};
    std::set<std::uint32_t> seen;
    const std::uint32_t lo = entry, hi = entry + limit;
    while (!todo.empty()) {
        auto [at, s] = std::move(todo.back());
        todo.pop_back();
        while (true) {
            if (at < lo || at >= hi || !image.InCode(at)) break;
            if (!seen.insert(at).second) break;
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(at), &h);
            if (h.flags & F_ERROR) throw std::runtime_error("code at " + Hex(at) + " does not decode");
            const std::uint32_t next = at + len;
            if (next > w.end) w.end = next;
            if (h.flags & F_IMM32) w.immediates.insert(h.imm.imm32);
            if (h.flags & F_DISP32) w.immediates.insert(h.disp.disp32);
            if (h.opcode == 0x80 && h.modrm_reg == 7 && h.modrm_mod == 1 && h.modrm_rm != 4 && h.imm.imm8 == 0)
                w.zeroByteTests.insert(h.disp.disp8);
            const std::uint8_t op = h.opcode;
            if (op == 0xD9 && (h.modrm == 0xFB || h.modrm == 0xFE || h.modrm == 0xFF)) w.sinCos = true;
            if (op == 0xC3) {
                w.returns.insert(0);
                break;
            }
            if (op == 0xC2) {
                w.returns.insert(h.imm.imm16);
                break;
            }
            if (op == 0xCC) break;
            if (op == 0xE8 || (op == 0xFF && h.modrm_reg == 2)) {
                if (op == 0xE8) {
                    w.calls.insert(image.Through(next + h.imm.imm32));
                } else if (s.reg[Ecx].kind == Tag::This) {
                    const Tag target = h.modrm_mod == 3 ? s.reg[h.modrm_rm] : Load(s, RmOperand(h));
                    if (target.kind == Tag::Entry) w.thisCalls.insert(target.slot);
                }
                s.reg[Eax] = s.reg[Ecx] = s.reg[Edx] = {};
            } else if (op == 0xE9 || op == 0xEB) {
                const std::uint32_t target = op == 0xE9 ? next + h.imm.imm32 : next + static_cast<std::int8_t>(h.imm.imm8);
                // A jump out of the window is a tail call into another function.
                if (target >= lo && target < hi) todo.emplace_back(target, s);
                break;
            } else if ((op >= 0x70 && op <= 0x7F) || op == 0xE3) {
                todo.emplace_back(next + static_cast<std::int8_t>(h.imm.imm8), s);
            } else if (op == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) {
                todo.emplace_back(next + h.imm.imm32, s);
            } else if (op == 0xFF && (h.modrm_reg == 4 || h.modrm_reg == 5)) {
                break;  // an indirect jump: a switch table or a tail call
            } else {
                Step(s, h);
                s.reg[Esp] = {Tag::Frame};
            }
            at = next;
        }
    }
    return w;
}

int MethodArguments(const Image& image, Va at, std::uint32_t limit) {
    const Walk w = WalkFunction(image, at, limit);
    return w.returns.size() == 1 ? *w.returns.begin() / 4 : -1;
}
#endif

}  // namespace uht::source
