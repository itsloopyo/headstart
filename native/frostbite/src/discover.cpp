// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>

namespace uht::frostbite::found {
namespace {

using cameraunlock::memory::Insn;

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4, kR8 = 8, kR9 = 9, kR10 = 10, kR11 = 11;

constexpr char kViewName[] = "UnknownView";
constexpr char kStatName[] = "impossibleCompletionTime";

// How far past a reference to a name its use is looked for, in instructions.
constexpr std::size_t kQueueReach = 64;
constexpr std::size_t kClockReach = 24;
// From the FOV's load to the setter's call: the load, the slot into rcx, the call.
constexpr std::size_t kArgReach = 3;
// How far back from a stack argument's store the lea that set its register is looked for, in instructions. Dead
// Space's queue loop sets the cull block's register about 38 instructions before its store, with no branch or call
// between.
constexpr std::size_t kLeaReach = 64;
// The smallest block: two 4x4 float transforms.
constexpr std::uint32_t kMinBlockBytes = 0x80;

bool IsCall(const Insn& i) { return i.opcode == 0xE8 && i.relative; }
bool IsRet(const Insn& i) { return i.opcode == 0xC3 || i.opcode == 0xC2; }
bool IsJmp(const Insn& i) { return (i.opcode == 0xEB || i.opcode == 0xE9) && i.relative; }
bool IsLea(const Insn& i) { return i.opcode == 0x8D && i.rex_w && i.HasMemory() && i.index == Insn::kNone && i.base != Insn::kRip; }

// mov dst, src between 64-bit registers, either encoding.
bool IsMovRegReg(const Insn& i, int dst, int src) {
    if (!i.rex_w || !i.has_modrm || i.mod != 3) return false;
    return (i.opcode == 0x8B && i.reg == dst && i.rm == src) || (i.opcode == 0x89 && i.rm == dst && i.reg == src);
}

// The register `i` copies `src` into, or -1.
int MovedFrom(const Insn& i, int src) {
    if (!i.rex_w || !i.has_modrm || i.mod != 3) return -1;
    if (i.opcode == 0x8B && i.rm == src) return i.reg;
    if (i.opcode == 0x89 && i.reg == src) return i.rm;
    return -1;
}

// mov qword ptr [rsp + disp], reg
bool IsStackArgStore(const Insn& i, std::int64_t disp) {
    return i.opcode == 0x89 && i.rex_w && i.IsMem(kRsp) && i.disp == disp;
}

// movss xmm, dword ptr [mem]
bool IsMovssLoad(const Insn& i) {
    return !i.vex && i.rep == 0xF3 && i.map == 1 && i.opcode == 0x0F && i.opcode2 == 0x10 && i.HasMemory();
}

// Whether `i` leaves something new in general register `r`, for the instructions a compiler puts
// between setting up an argument and storing it.
bool Writes(const Insn& i, int r) {
    if (IsCall(i)) return r == kRax || r == kRcx || r == kRdx || r == kR8 || r == kR9 || r == kR10 || r == kR11;
    if (i.opcode >= 0xB8 && i.opcode <= 0xBF && i.map == 0) return (i.opcode - 0xB8 + (i.rex_b ? 8 : 0)) == r;
    if (!i.has_modrm || i.map != 0) return false;
    switch (i.opcode) {
        case 0x8B: case 0x8D: case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33:
            return i.reg == r;
        case 0x89: case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31: case 0xC7: case 0x81: case 0x83:
            return i.mod == 3 && i.rm == r;
        default:
            return false;
    }
}

}  // namespace

std::string Hex(std::uint64_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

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
        const Range r{s->VirtualAddress, s->VirtualAddress + s->Misc.VirtualSize};
        if (r.second <= r.first || !Has(r.first, r.second - r.first)) continue;
        const DWORD c = s->Characteristics;
        const bool exec = (c & IMAGE_SCN_MEM_EXECUTE) != 0, write = (c & IMAGE_SCN_MEM_WRITE) != 0;
        if (exec && !write) code_.push_back(r);
        else if (!exec && write) data_.push_back(r);
        else if (!exec && !write && (c & IMAGE_SCN_CNT_INITIALIZED_DATA)) rdata_.push_back(r);
    }
    if (code_.empty()) throw std::runtime_error("the image has no code section");
    if (rdata_.empty()) throw std::runtime_error("the image has no read-only data section");
    const IMAGE_DATA_DIRECTORY& ex = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    pdata_ = {ex.VirtualAddress, ex.VirtualAddress + ex.Size};
    if (pdata_.second <= pdata_.first || !Has(pdata_.first, pdata_.second - pdata_.first))
        throw std::runtime_error("the image has no exception directory");
}

bool Image::In(const std::vector<Range>& ranges, std::uint32_t rva) {
    return std::any_of(ranges.begin(), ranges.end(), [&](const Range& r) { return rva >= r.first && rva < r.second; });
}

bool Image::InWritableData(std::uint32_t rva) const { return In(data_, rva); }

std::vector<std::uint32_t> Image::PointersTo(std::uint32_t rva) const {
    std::vector<std::uint32_t> out;
    const std::uint64_t value = pointersAt_ + rva;
    for (const std::vector<Range>* sections : {&rdata_, &data_}) {
        for (const auto& [b, e] : *sections) {
            for (std::uint32_t at = (b + 7) & ~7u; at + 8 <= e; at += 8) {
                std::uint64_t v;
                std::memcpy(&v, base_ + at, 8);
                if (v == value) out.push_back(at);
            }
        }
    }
    return out;
}

std::vector<std::uint32_t> Image::LeasOfRax(std::uint32_t rva) const {
    std::vector<std::uint32_t> out;
    for (const auto& [b, e] : code_) {
        for (std::uint32_t at = b; at + 7 <= e; ++at) {
            const std::uint8_t* p = base_ + at;
            if (p[0] != 0x48 || p[1] != 0x8D || p[2] != 0x05) continue;
            std::int32_t rel;
            std::memcpy(&rel, p + 3, 4);
            if (static_cast<std::int64_t>(at) + 7 + rel == rva) out.push_back(at);
        }
    }
    return out;
}

std::vector<std::uint32_t> Image::LeasFrom(std::uint32_t disp, int reg) const {
    std::vector<std::uint32_t> out;
    for (const auto& [b, e] : code_) {
        for (std::uint32_t at = b; at + 7 <= e; ++at) {
            const std::uint8_t* p = base_ + at;
            if ((p[0] & 0xF8) != 0x48 || p[1] != 0x8D) continue;
            std::uint32_t d;
            std::memcpy(&d, p + 3, 4);
            if (d != disp) continue;
            const std::optional<Insn> i = Decode(at);
            if (i && IsLea(*i) && i->reg == reg && i->disp == disp) out.push_back(at);
        }
    }
    return out;
}

std::vector<std::uint32_t> Image::StubsReturning(std::uint32_t rva) const {
    std::vector<std::uint32_t> out;
    for (const std::uint32_t at : LeasOfRax(rva))
        if (Has(at, 8) && base_[at + 7] == 0xC3) out.push_back(at);
    return out;
}

std::vector<std::uint32_t> Image::FindString(const char* text) const {
    std::vector<std::uint32_t> out;
    const std::size_t n = std::strlen(text) + 1;
    for (const auto& [b, e] : rdata_) {
        const std::uint8_t* from = base_ + b;
        const std::uint8_t* to = base_ + e;
        const auto* needle = reinterpret_cast<const std::uint8_t*>(text);
        for (const std::uint8_t* p = from; p + n <= to;) {
            p = std::search(p, to, needle, needle + n);
            if (p + n > to) break;
            if (p > from && p[-1] == 0) out.push_back(static_cast<std::uint32_t>(p - base_));
            ++p;
        }
    }
    return out;
}

std::vector<std::uint32_t> Image::RipRefs(std::uint32_t target) const {
    std::vector<std::uint32_t> out;
    // A RIP-relative operand's displacement is the last four bytes of the instruction, or is followed by an
    // immediate of up to four. Every place a displacement could sit is tried, and the function holding it is
    // decoded from its start: decoding back from the displacement would find "8D 05" inside "48 8D 05" first and
    // put the instruction a byte late.
    for (const auto& [b, e] : code_) {
        for (std::uint32_t at = b + 2; at + 4 <= e; ++at) {
            std::int32_t d;
            std::memcpy(&d, base_ + at, 4);
            const std::int64_t delta = static_cast<std::int64_t>(target) - (static_cast<std::int64_t>(at) + 4 + d);
            if (delta < 0 || delta > 4) continue;
            const auto part = PartOf(at);
            if (!part) continue;
            for (std::uint32_t p = part->first; p <= at;) {
                const auto i = Decode(p);
                if (!i) break;
                if (i->rva + i->len > at) {
                    if (i->IsRipRelative() && i->RipTarget() == target) out.push_back(i->rva);
                    break;
                }
                p += i->len;
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::uint32_t> Image::CallsTo(std::uint32_t target) const {
    std::vector<std::uint32_t> out;
    for (const auto& [b, e] : code_) {
        for (std::uint32_t at = b; at + 5 <= e; ++at) {
            if (base_[at] != 0xE8) continue;
            std::int32_t rel;
            std::memcpy(&rel, base_ + at + 1, 4);
            if (static_cast<std::int64_t>(at) + 5 + rel == target) out.push_back(at);
        }
    }
    return out;
}

std::vector<std::uint32_t> Image::FindInCode(const std::uint8_t* bytes, std::size_t n) const {
    std::vector<std::uint32_t> out;
    for (const auto& [b, e] : code_) {
        const std::uint8_t* from = base_ + b;
        const std::uint8_t* to = base_ + e;
        for (const std::uint8_t* p = from; p + n <= to;) {
            p = std::search(p, to, bytes, bytes + n);
            if (p + n > to) break;
            out.push_back(static_cast<std::uint32_t>(p - base_));
            ++p;
        }
    }
    return out;
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> Image::PartOf(std::uint32_t rva) const {
    const auto* first = reinterpret_cast<const RUNTIME_FUNCTION*>(base_ + pdata_.first);
    const auto* last = first + (pdata_.second - pdata_.first) / sizeof(RUNTIME_FUNCTION);
    const auto* it = std::upper_bound(first, last, rva, [](std::uint32_t v, const RUNTIME_FUNCTION& f) { return v < f.BeginAddress; });
    if (it == first) return std::nullopt;
    --it;
    if (rva >= it->EndAddress) return std::nullopt;
    return std::make_pair(static_cast<std::uint32_t>(it->BeginAddress), static_cast<std::uint32_t>(it->EndAddress));
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> Image::FunctionAt(std::uint32_t rva) const {
    const auto* first = reinterpret_cast<const RUNTIME_FUNCTION*>(base_ + pdata_.first);
    const auto* last = first + (pdata_.second - pdata_.first) / sizeof(RUNTIME_FUNCTION);
    const auto* it = std::lower_bound(first, last, rva, [](const RUNTIME_FUNCTION& f, std::uint32_t v) { return f.BeginAddress < v; });
    if (it == last || it->BeginAddress != rva) return std::nullopt;
    // The entry a chained entry's unwind info names last, after its unwind codes: the function it belongs to.
    const auto rootOf = [&](const RUNTIME_FUNCTION& f) -> std::optional<std::uint32_t> {
        const RUNTIME_FUNCTION* at = &f;
        for (int depth = 0; depth < 8; ++depth) {
            // An odd UnwindData names another entry, not unwind info.
            if ((at->UnwindData & 1) || !Has(at->UnwindData, 4)) return std::nullopt;
            const std::uint8_t* info = base_ + at->UnwindData;
            if (!((info[0] >> 3) & UNW_FLAG_CHAININFO)) return at->BeginAddress;
            const std::uint32_t chained = at->UnwindData + 4 + ((info[2] + 1u) & ~1u) * 2;
            if (!Has(chained, sizeof(RUNTIME_FUNCTION))) return std::nullopt;
            at = reinterpret_cast<const RUNTIME_FUNCTION*>(base_ + chained);
        }
        return std::nullopt;
    };
    if (rootOf(*it) != rva) return std::nullopt;
    std::uint32_t end = it->EndAddress;
    for (const RUNTIME_FUNCTION* next = it + 1; next != last && next->BeginAddress == end && rootOf(*next) == rva; ++next) end = next->EndAddress;
    return std::make_pair(rva, end);
}

std::optional<Insn> Image::Decode(std::uint32_t rva) const {
    for (const auto& [b, e] : code_) {
        if (rva < b || rva >= e) continue;
        Insn i;
        if (!cameraunlock::memory::DecodeX64(base_ + rva, e - rva, rva, i)) return std::nullopt;
        return i;
    }
    return std::nullopt;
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

namespace {

std::vector<std::uint32_t> RefsToString(const Image& image, const char* text) {
    const auto strings = image.FindString(text);
    if (strings.empty()) throw std::runtime_error(std::string("the string \"") + text + "\" is not in the exe");
    std::vector<std::uint32_t> refs;
    for (const std::uint32_t s : strings)
        for (const std::uint32_t r : image.RipRefs(s)) refs.push_back(r);
    if (refs.empty()) throw std::runtime_error(std::string("no code names the string \"") + text + "\"");
    return refs;
}

// The lea that last set `reg` before code[at], or nothing when something else did, a branch or call comes first,
// or none is within kLeaReach. Writes() knows only the common writes, so the search stops at control flow, where a
// lea from another path could otherwise be taken.
const Insn* LeaInto(const std::vector<Insn>& code, std::size_t at, int reg) {
    for (std::size_t k = at; k-- > 0 && at - k <= kLeaReach;) {
        if (IsCall(code[k]) || IsJmp(code[k]) || IsRet(code[k]) || code[k].relative) return nullptr;
        if (!Writes(code[k], reg)) continue;
        return IsLea(code[k]) && code[k].reg == reg ? &code[k] : nullptr;
    }
    return nullptr;
}

void FindViewSetup(const Image& image, Found& f) {
    std::vector<Found> matches;
    for (const std::uint32_t ref : RefsToString(image, kViewName)) {
        const auto part = image.PartOf(ref);
        if (!part) continue;
        const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
        std::size_t k = 0;
        while (k < code.size() && code[k].rva != ref) ++k;
        if (k == code.size() || code[k].opcode != 0x8D) continue;
        const Insn* fifth = nullptr;
        const Insn* sixth = nullptr;
        for (std::size_t j = k + 1; j < code.size() && j <= k + kQueueReach; ++j) {
            const Insn& i = code[j];
            if (IsRet(i) || IsJmp(i)) break;
            if (IsStackArgStore(i, 0x20)) fifth = LeaInto(code, j, i.reg);
            if (IsStackArgStore(i, 0x28)) sixth = LeaInto(code, j, i.reg);
            // A seventh argument would be dropped by the detour, which forwards six.
            if (IsStackArgStore(i, 0x30)) break;
            if (!IsCall(i)) continue;
            // The cull block is the fifth argument, the view block the sixth, both off the request.
            if (fifth && sixth && fifth->base == sixth->base && sixth->disp - fifth->disp >= kMinBlockBytes) {
                Found m;
                m.queueCall = i.rva;
                m.setupView = i.target;
                m.blockBytes = static_cast<std::uint32_t>(sixth->disp - fifth->disp);
                matches.push_back(m);
            }
            break;
        }
    }
    if (matches.size() != 1)
        throw std::runtime_error("expected one call after a use of \"UnknownView\" that hands over two blocks off one request, found " +
                                 std::to_string(matches.size()));
    f.queueCall = matches[0].queueCall;
    f.setupView = matches[0].setupView;
    f.blockBytes = matches[0].blockBytes;
}

// The setup hands the view block to a copy into the slot that first tests whether anything changed: it loads the
// block's first transform's rows ([rdx + 0], [rdx + 0x10], ...) and one field past both transforms, comparing each
// with the slot's (cmpeqps), before its first store (at +2298ED0 in Dead Space 1.0, the rows at 0 to 0x30 and the
// field at 0x80). The second transform is the gap between: it starts where the first one's rows end, and is as long.
// A transform is four rows, so this checks the block is laid out that way and refuses any other layout, rather than
// finding a start that could be anything but 0x40.
void FindSecondTransform(const Image& image, Found& f) {
    const auto part = image.PartOf(f.setupView);
    if (!part) throw std::runtime_error("the view setup " + Hex(f.setupView) + " has no unwind entry");
    std::set<std::uint32_t> callees;
    for (const Insn& i : image.DecodeRange(part->first, part->second))
        if (IsCall(i)) callees.insert(i.target);
    std::set<std::uint32_t> found;
    for (const std::uint32_t callee : callees) {
        std::vector<std::int64_t> loads;
        bool compares = false;
        for (const Insn& i : image.DecodeRange(callee, callee + 0x200)) {
            if (IsRet(i) || IsCall(i)) break;
            const bool vecLoad = i.map == 1 && (i.opcode2 == 0x10 || i.opcode2 == 0x28) && i.rep == 0 && i.HasMemory();
            const bool vecStore = i.map == 1 && (i.opcode2 == 0x11 || i.opcode2 == 0x29) && i.rep == 0 && i.HasMemory();
            if (vecStore) break;
            if (vecLoad && i.IsMem(kRdx)) loads.push_back(i.disp);
            if (i.map == 1 && i.opcode2 == 0xC2 && i.has_imm && i.imm == 0) compares = true;
        }
        if (!compares || loads.size() < 5) continue;
        std::sort(loads.begin(), loads.end());
        loads.erase(std::unique(loads.begin(), loads.end()), loads.end());
        std::size_t rows = 0;
        while (rows < loads.size() && loads[rows] == static_cast<std::int64_t>(rows) * 0x10) ++rows;
        const std::int64_t end = static_cast<std::int64_t>(rows) * 0x10;
        if (rows != 4 || loads.size() != rows + 1 || loads.back() != 2 * end || 2 * end + 0x10 > f.blockBytes) continue;
        found.insert(static_cast<std::uint32_t>(end));
    }
    if (found.size() != 1)
        throw std::runtime_error("expected the view setup to call one copy that tests a block's first transform and the field past both before "
                                 "taking it, found " + std::to_string(found.size()));
    f.secondTransform = *found.begin();
}

void FindFov(const Image& image, Found& f) {
    const auto part = image.PartOf(f.setupView);
    if (!part || part->first != f.setupView) throw std::runtime_error("the view setup " + Hex(f.setupView) + " has no unwind entry of its own");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    int slot = -1, desc = -1;
    for (const Insn& i : code) {
        if (IsCall(i)) break;
        if (slot < 0) slot = MovedFrom(i, kRcx);
        if (desc < 0) desc = MovedFrom(i, kR9);
    }
    if (slot < 0 || desc < 0) throw std::runtime_error("the view setup does not keep its slot and description in registers before its first call");
    // Calls on the slot itself, the FOV in xmm1 from the description; and calls on a view inside the slot.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> onSlot;  // (description offset, callee)
    std::set<std::uint32_t> onInner;
    for (std::size_t k = 0; k < code.size(); ++k) {
        if (!IsCall(code[k])) continue;
        const Insn* load = nullptr;
        bool slotInRcx = false, innerInRcx = false;
        for (std::size_t j = k; j-- > 0 && k - j <= kArgReach;) {
            const Insn& i = code[j];
            if (IsCall(i)) break;
            if (!load && IsMovssLoad(i) && i.reg == 1 && i.IsMem(desc)) load = &i;
            if (IsMovRegReg(i, kRcx, slot)) slotInRcx = true;
            if (IsLea(i) && i.reg == kRcx && i.base == slot && i.disp > 0) innerInRcx = true;
        }
        if (load && slotInRcx) onSlot.emplace_back(static_cast<std::uint32_t>(load->disp), code[k].target);
        if (innerInRcx) onInner.insert(code[k].target);
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> setters;
    for (const auto& c : onSlot)
        if (onInner.count(c.second)) setters.push_back(c);
    if (setters.size() != 1)
        throw std::runtime_error("expected one setter the view setup hands a description float on the slot and again on a view inside it, found " +
                                 std::to_string(setters.size()));
    f.descFovY = setters[0].first;
    f.fovSetter = setters[0].second;
}

void FindClock(const Image& image, Found& f) {
    std::set<std::uint32_t> floats;
    for (const std::uint32_t ref : RefsToString(image, kStatName)) {
        const std::vector<Insn> code = image.DecodeRange(ref, ref + kClockReach * 15);
        for (std::size_t k = 0; k < code.size() && k < kClockReach; ++k) {
            const Insn& i = code[k];
            if (IsRet(i)) break;
            if (IsMovssLoad(i) && i.IsRipRelative() && image.InWritableData(i.RipTarget())) floats.insert(i.RipTarget());
        }
    }
    // Nothing in the code stores to the clock by a RIP-relative movss (2026-11-12, build 63EC479A), so it cannot
    // be told from a constant by its writes. A wrong float that never changes holds the pose off for good; one that
    // moves in menus or cutscenes would let the pose through there, so a new build's clock is checked in game.
    if (floats.size() != 1)
        throw std::runtime_error("expected one float of writable data read beside \"impossibleCompletionTime\", found " + std::to_string(floats.size()));
    f.clock = *floats.begin();
}

bool IsJe(const Insn& i) { return i.relative && (i.opcode == 0x74 || (i.map == 1 && i.opcode2 == 0x84)); }

// test r, r between 64-bit registers.
bool IsTestSelf(const Insn& i, int r) { return i.opcode == 0x85 && i.rex_w && i.has_modrm && i.mod == 3 && i.reg == r && i.rm == r; }

// mov r32, dword ptr [rip + x] (no REX.W), the global's RVA, or 0.
std::uint32_t DwordGlobalInto(const Insn& i, int r) {
    return i.opcode == 0x8B && !i.rex_w && i.reg == r && i.IsRipRelative() ? i.RipTarget() : 0;
}

// The instructions of the function holding `rva`, and the index of the one at `rva`; false when it does not decode.
bool CodeAround(const Image& image, std::uint32_t rva, std::vector<Insn>& code, std::size_t& at) {
    const auto part = image.PartOf(rva);
    if (!part) return false;
    code = image.DecodeRange(part->first, part->second);
    for (at = 0; at < code.size() && code[at].rva < rva; ++at) {
    }
    return at < code.size() && code[at].rva == rva;
}

void FindPlayerChain(const Image& image, Player& p) {
    // sub rcx, rdx; add rcx, rax; call
    static constexpr std::uint8_t kShift[] = {0x48, 0x2B, 0xCA, 0x48, 0x03, 0xC8, 0xE8};
    std::vector<Player> matches;
    for (const std::uint32_t hit : image.FindInCode(kShift, sizeof kShift)) {
        std::vector<Insn> code;
        std::size_t k = 0;
        if (!CodeAround(image, hit, code, k) || k < 10 || k + 2 >= code.size()) continue;
        const Insn* c = &code[k - 10];
        // The ten instructions before the shift: the context global loaded, the manager read off it and tested, index 0
        // handed to findPlayer, its answer tested, then the two shift globals loaded into ecx and edx.
        if (!(c[0].opcode == 0x8B && c[0].rex_w && c[0].reg == kRax && c[0].IsRipRelative() && image.InWritableData(c[0].RipTarget()))) continue;
        if (!(c[1].opcode == 0x8B && c[1].rex_w && c[1].reg == kRcx && c[1].IsMem(kRax) && c[1].disp > 0)) continue;
        if (!IsTestSelf(c[2], kRcx) || !IsJe(c[3])) continue;
        if (!((c[4].opcode == 0x33 || c[4].opcode == 0x31) && c[4].mod == 3 && c[4].reg == kRdx && c[4].rm == kRdx)) continue;
        if (!IsCall(c[5]) || !IsTestSelf(c[6], kRax) || !IsJe(c[7])) continue;
        const std::uint32_t add = DwordGlobalInto(c[8], kRcx), sub = DwordGlobalInto(c[9], kRdx);
        if (!add || !sub || !IsCall(code[k + 2])) continue;
        Player m;
        m.context = c[0].RipTarget();
        m.players = static_cast<std::uint32_t>(c[1].disp);
        m.findPlayer = c[5].target;
        m.shiftAdd = add;
        m.shiftSub = sub;
        m.character = code[k + 2].target;
        matches.push_back(m);
    }
    if (matches.empty()) throw std::runtime_error("no code finds the first player's character as Dead Space 1.0 does");
    for (const Player& m : matches)
        if (m.context != matches[0].context || m.players != matches[0].players || m.findPlayer != matches[0].findPlayer ||
            m.shiftAdd != matches[0].shiftAdd || m.shiftSub != matches[0].shiftSub || m.character != matches[0].character)
            throw std::runtime_error("the " + std::to_string(matches.size()) + " places that find the first player's character disagree");
    const Player& m = matches[0];
    p.context = m.context;
    p.players = m.players;
    p.findPlayer = m.findPlayer;
    p.shiftAdd = m.shiftAdd;
    p.shiftSub = m.shiftSub;
    p.character = m.character;
}

void FindHeadBone(const Image& image, Player& p) {
    std::uint8_t movEdx[5] = {0xBA};
    std::memcpy(movEdx + 1, &kHeadBoneHash, 4);
    struct Match {
        std::uint32_t bone, base, animatable, super;
    };
    std::vector<Match> matches;
    for (const std::uint32_t hit : image.FindInCode(movEdx, sizeof movEdx)) {
        std::vector<Insn> code;
        std::size_t k = 0;
        if (!CodeAround(image, hit, code, k)) continue;
        // The animatable's bones, lea rcx, [entity + base], set within three instructions either side of the hash.
        const Insn* base = nullptr;
        const Insn* call = nullptr;
        for (std::size_t j = k >= 3 ? k - 3 : 0; j < code.size() && j <= k + 3; ++j) {
            if (j > k && IsCall(code[j])) {
                call = &code[j];
                break;
            }
            if (IsLea(code[j]) && code[j].reg == kRcx && code[j].disp > 0) base = &code[j];
        }
        if (!base || !call) continue;
        // The class the function checks the entity against: the one lea of writable data before the hash.
        std::set<std::uint32_t> classes;
        for (std::size_t j = 0; j < k; ++j)
            if (code[j].opcode == 0x8D && code[j].rex_w && code[j].IsRipRelative() && image.InWritableData(code[j].RipTarget()))
                classes.insert(code[j].RipTarget());
        if (classes.size() != 1) continue;
        // The walk up the class's supers: cmp class, wanted; je; mov class, [class + super].
        std::set<std::uint32_t> supers;
        for (std::size_t j = 0; j + 2 < code.size(); ++j) {
            const Insn& cmp = code[j];
            const Insn& up = code[j + 2];
            if (!((cmp.opcode == 0x3B || cmp.opcode == 0x39) && cmp.rex_w && cmp.has_modrm && cmp.mod == 3) || !IsJe(code[j + 1])) continue;
            if (up.opcode == 0x8B && up.rex_w && up.IsMem(up.reg) && up.disp > 0 && (up.reg == cmp.reg || up.reg == cmp.rm))
                supers.insert(static_cast<std::uint32_t>(up.disp));
        }
        if (supers.size() != 1) continue;
        matches.push_back({call->target, static_cast<std::uint32_t>(base->disp), *classes.begin(), *supers.begin()});
    }
    if (matches.empty())
        throw std::runtime_error("no function asks for the head bone's hash on an animatable it has checked the class of by walking its supers");
    for (const Match& m : matches)
        if (m.bone != matches[0].bone || m.base != matches[0].base || m.animatable != matches[0].animatable || m.super != matches[0].super)
            throw std::runtime_error("the " + std::to_string(matches.size()) + " functions that ask for the head bone disagree");
    p.bone = matches[0].bone;
    p.boneBase = matches[0].base;
    p.animatable = matches[0].animatable;
    p.super = matches[0].super;
}

}  // namespace

namespace {

// How many slots of a class's table of virtual functions are looked through for its update.
constexpr std::uint32_t kSlotReach = 160;

// The ClassInfo the game's type info registers under `name`: the name's string, the type data whose first word points
// at it, and the registration that hands that data over (lea rdx, [data]) with the ClassInfo (lea rcx, [ClassInfo],
// writable data) within the next few instructions.
std::uint32_t ClassNamed(const Image& image, const char* name) {
    std::set<std::uint32_t> classes;
    for (const std::uint32_t text : image.FindString(name)) {
        for (const std::uint32_t data : image.PointersTo(text)) {
            if (!image.InWritableData(data)) continue;
            for (const std::uint32_t ref : image.RipRefs(data)) {
                std::vector<Insn> code;
                std::size_t k = 0;
                if (!CodeAround(image, ref, code, k)) continue;
                const Insn& lea = code[k];
                if (!(lea.opcode == 0x8D && lea.rex_w && lea.reg == kRdx && lea.IsRipRelative())) continue;
                for (std::size_t j = k + 1; j < code.size() && j <= k + 3 && !IsCall(code[j]); ++j) {
                    const Insn& ci = code[j];
                    if (ci.opcode == 0x8D && ci.rex_w && ci.reg == kRcx && ci.IsRipRelative() && image.InWritableData(ci.RipTarget())) {
                        classes.insert(ci.RipTarget());
                        break;
                    }
                }
            }
        }
    }
    if (classes.size() != 1)
        throw std::runtime_error(std::to_string(classes.size()) + " ClassInfos are registered with the type data named \"" + std::string(name) +
                                 "\"; one was expected");
    return *classes.begin();
}

// The class's table of virtual functions: the one table in the read-only data whose slot 0 is the stub that returns
// its ClassInfo.
std::uint32_t TableOf(const Image& image, std::uint32_t classInfo, const char* name) {
    std::set<std::uint32_t> tables;
    for (const std::uint32_t stub : image.StubsReturning(classInfo))
        for (const std::uint32_t at : image.PointersTo(stub))
            if (!image.InWritableData(at)) tables.insert(at);
    if (tables.size() != 1)
        throw std::runtime_error(std::to_string(tables.size()) + " tables of virtual functions start with the type getter of " + name +
                                 "; one was expected");
    return *tables.begin();
}

bool IsOne(const Image& image, const Insn& i) {
    if (!(!i.vex && i.rep == 0xF3 && i.map == 1 && i.opcode2 == 0x10 && i.IsRipRelative() && image.Has(i.RipTarget(), 4))) return false;
    float v;
    std::memcpy(&v, image.At(i.RipTarget()), 4);
    return v == 1.0f;
}

// The short conditional jumps in `code` whose target takes opacity 1.0: a load of the constant 1.0, or a copy from a
// register the constant was last loaded into before the jump.
std::vector<std::uint32_t> BranchesToOpaque(const Image& image, const std::vector<Insn>& code) {
    std::vector<std::uint32_t> out;
    for (std::size_t k = 0; k < code.size(); ++k) {
        const Insn& b = code[k];
        if (!(b.relative && b.len == 2 && b.opcode >= 0x70 && b.opcode <= 0x7F)) continue;
        std::size_t t = 0;
        while (t < code.size() && code[t].rva < b.target) ++t;
        if (t == code.size() || code[t].rva != b.target) continue;
        const Insn& at = code[t];
        bool opaque = IsOne(image, at);
        if (!opaque && !at.vex && at.rep == 0 && at.map == 1 && at.opcode2 == 0x28 && at.mod == 3) {
            for (std::size_t j = k; j-- > 0;) {
                const Insn& w = code[j];
                if (IsCall(w)) break;
                if (w.map != 1 || !w.has_modrm || w.reg != at.rm || ((w.opcode2 == 0x11 || w.opcode2 == 0x29) && w.mod != 3)) continue;
                opaque = IsOne(image, w);
                break;
            }
        }
        if (opaque) out.push_back(b.rva);
    }
    return out;
}

// Whether `code` tests the opacity it settles on against 1.0: subss, andps (its size), comiss, setbe.
bool TestsForOpaque(const std::vector<Insn>& code) {
    for (std::size_t k = 0; k + 3 < code.size(); ++k) {
        const Insn& sub = code[k];
        if (!(sub.map == 1 && sub.opcode2 == 0x5C && sub.rep == 0xF3)) continue;
        bool andps = false, comiss = false;
        for (std::size_t j = k + 1; j < code.size() && j <= k + 6; ++j) {
            const Insn& i = code[j];
            if (i.map != 1) continue;
            if (i.opcode2 == 0x54 && i.rep == 0) andps = true;
            else if (i.opcode2 == 0x2F && andps) comiss = true;
            else if (i.opcode2 == 0x96 && comiss) return true;
        }
    }
    return false;
}

// The branch to opaque in the one update of the class named `name` that reads as above.
std::uint32_t FadeBranch(const Image& image, const char* name) {
    const std::uint32_t classInfo = ClassNamed(image, name);
    const std::uint32_t table = TableOf(image, classInfo, name);
    std::set<std::uint32_t> found;
    for (std::uint32_t slot = 0; slot < kSlotReach && image.Has(table + slot * 8ull, 8); ++slot) {
        std::uint64_t pointer;
        std::memcpy(&pointer, image.At(table + slot * 8), 8);
        const std::uint64_t fn = pointer - image.PointersAt();
        if (pointer < image.PointersAt() || fn > 0xFFFFFFFFull || !image.Decode(static_cast<std::uint32_t>(fn))) break;
        const auto function = image.FunctionAt(static_cast<std::uint32_t>(fn));
        if (!function) continue;
        const std::vector<Insn> code = image.DecodeRange(function->first, function->second);
        if (!TestsForOpaque(code)) continue;
        const std::vector<std::uint32_t> branches = BranchesToOpaque(image, code);
        if (branches.size() == 1) found.insert(branches[0]);
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " updates in the table of " + name +
                                 " branch once to opacity 1.0 and test whether the opacity is 1.0; one was expected");
    return *found.begin();
}

// How far into a table of virtual functions a light entity's transform setter is looked for, and how many
// instructions into the manager's setter its handle split is.
constexpr std::uint32_t kLightSlotReach = 64;
constexpr std::size_t kSplitReach = 8;

// The thunk at `rva` that loads the light manager and jumps through one of its slots (discover.h); true with the
// manager's global and the slot.
bool ReadsAsManagerThunk(const Image& image, std::uint32_t rva, LightSetter& out) {
    const std::vector<Insn> code = image.DecodeRange(rva, rva + 32);
    if (code.size() < 6) return false;
    if (!IsMovRegReg(code[0], kR9, kRcx) || !IsMovRegReg(code[1], kR8, kRdx)) return false;
    const Insn& load = code[2];
    if (!(load.opcode == 0x8B && load.rex_w && load.reg == kRcx && load.IsRipRelative() && image.InWritableData(load.RipTarget()))) return false;
    const Insn& handle = code[3];
    if (!(handle.opcode == 0x8B && !handle.rex_w && handle.reg == kRdx && handle.IsMem(kR9) && handle.disp == 0)) return false;
    const Insn& table = code[4];
    if (!(table.opcode == 0x8B && table.rex_w && table.reg == kRax && table.IsMem(kRcx) && table.disp == 0)) return false;
    const Insn& jump = code[5];
    if (!(jump.opcode == 0xFF && jump.reg == 4 && jump.IsMem(kRax) && jump.disp > 0 && jump.disp % 8 == 0)) return false;
    out.manager = load.RipTarget();
    out.slot = static_cast<std::uint32_t>(jump.disp);
    return true;
}

}  // namespace

LightSetter DiscoverLightSetter(const Image& image) {
    constexpr char kName[] = "PbrSpotLightEntity";
    const std::uint32_t table = TableOf(image, ClassNamed(image, kName), kName);
    // The stub is shared by every LocalLightEntity class, so a scan running on into a neighbouring class's table finds
    // it again.
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (std::uint32_t slot = 1; slot < kLightSlotReach && image.Has(table + slot * 8ull, 8); ++slot) {
        std::uint64_t pointer;
        std::memcpy(&pointer, image.At(table + slot * 8), 8);
        const std::uint64_t fn = pointer - image.PointersAt();
        if (pointer < image.PointersAt() || fn > 0xFFFFFFFFull || !image.Decode(static_cast<std::uint32_t>(fn))) break;
        const std::vector<Insn> stub = image.DecodeRange(static_cast<std::uint32_t>(fn), static_cast<std::uint32_t>(fn) + 16);
        if (stub.size() < 2) continue;
        const Insn& add = stub[0];
        if (!(add.opcode == 0x83 && add.rex_w && add.mod == 3 && add.reg == 0 && add.rm == kRcx) || !(stub[1].opcode == 0xE9 && stub[1].relative))
            continue;
        LightSetter s;
        if (ReadsAsManagerThunk(image, stub[1].target, s)) found.insert({s.manager, s.slot});
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " slots of " + kName +
                                 "'s table pass the light's handle on to the light manager by a thunk; one was expected");
    return {found.begin()->first, found.begin()->second};
}

bool SplitsLightHandle(const Image& image, std::uint32_t rva) {
    const std::vector<Insn> code = image.DecodeRange(rva, rva + 64);
    int shift = -1;
    std::uint32_t mask = 0;
    for (std::size_t k = 0; k < code.size() && k < kSplitReach; ++k) {
        const Insn& i = code[k];
        if (IsRet(i) || IsJmp(i) || IsCall(i)) return false;
        if (i.opcode == 0xC1 && !i.rex_w && i.mod == 3 && i.reg == 5 && i.rm == kRax && i.has_imm && i.imm > 0 && i.imm < 32)
            shift = static_cast<int>(i.imm);
        if (i.opcode == 0x81 && !i.rex_w && i.mod == 3 && i.reg == 4 && i.rm == kRdx) mask = static_cast<std::uint32_t>(i.imm);
        if (shift > 0 && mask == (1u << shift) - 1) return true;
    }
    return false;
}

namespace {

// How many of the light manager's virtual functions are looked through for the one that makes a light.
constexpr std::uint32_t kManagerSlotReach = 32;
// How many instructions past a call to the store the handle it returned is kept within.
constexpr std::size_t kKeepReach = 10;

std::vector<Insn> FunctionCode(const Image& image, std::uint32_t rva) {
    const auto function = image.FunctionAt(rva);
    return function ? image.DecodeRange(function->first, function->second) : std::vector<Insn>{};
}

// The store's slot `code` hangs a light from its description's parent through; 0 when it does not.
std::uint32_t ParentSlot(const Image& image, const std::vector<Insn>& code, std::uint32_t store) {
    for (std::size_t k = 0; k + 4 < code.size(); ++k) {
        const Insn& test = code[k];
        if (!(test.opcode == 0x83 && !test.rex_w && test.reg == 7 && test.HasMemory() && test.imm == 0 && test.disp > 0)) continue;
        const Insn& lea = code[k + 1];
        if (!(IsLea(lea) && lea.reg == kRdx && lea.base == test.base && lea.disp == test.disp)) continue;
        if (code[k + 2].opcode != 0x74) continue;
        if (!(IsLea(code[k + 3]) && code[k + 3].reg == kRcx) || !IsCall(code[k + 4])) continue;
        LightSetter thunk;
        if (ReadsAsManagerThunk(image, code[k + 4].target, thunk) && thunk.manager == store) return thunk.slot;
    }
    return 0;
}

// The offset from a light that the transform setter `code` hands the store's thunk: lea rcx, [rax + n] before each jump
// to it. 0 when they differ or there is none.
std::int64_t TransformOffset(const std::vector<Insn>& code) {
    std::set<std::int64_t> offsets;
    for (const Insn& i : code)
        if (IsLea(i) && i.reg == kRcx && i.base == kRax) offsets.insert(i.disp);
    return offsets.size() == 1 ? *offsets.begin() : 0;
}

// Whether `code` returns rax plus `offset`: add rax, offset; add rsp, n; ret.
bool ReturnsPast(const std::vector<Insn>& code, std::int64_t offset) {
    const auto adds = [](const Insn& i, int reg) { return i.opcode == 0x83 && i.rex_w && i.mod == 3 && i.reg == 0 && i.rm == reg; };
    for (std::size_t k = 0; k + 2 < code.size(); ++k)
        if (adds(code[k], kRax) && code[k].imm == offset && adds(code[k + 1], kRsp) && IsRet(code[k + 2])) return true;
    return false;
}

// The store's slots `code` calls and keeps the returned handle of.
void KeptHandles(const std::vector<Insn>& code, std::uint32_t store, std::set<std::uint32_t>& slots) {
    bool loaded = false;
    for (std::size_t k = 0; k < code.size(); ++k) {
        const Insn& i = code[k];
        if (i.opcode == 0x8B && i.rex_w && i.reg == kRcx && i.IsRipRelative()) loaded = i.RipTarget() == store;
        const bool call = i.opcode == 0xFF && i.reg == 2;
        if (call && loaded && i.IsMem(kRax) && i.disp > 0 && i.disp % 8 == 0) {
            for (std::size_t j = k + 1; j < code.size() && j <= k + kKeepReach; ++j) {
                const Insn& keep = code[j];
                if (IsCall(keep) || IsRet(keep) || keep.opcode == 0xFF) break;
                if (keep.opcode == 0x89 && !keep.rex_w && keep.reg == kRax && keep.HasMemory()) {
                    slots.insert(static_cast<std::uint32_t>(i.disp));
                    break;
                }
            }
        }
        if (call || IsCall(i)) loaded = false;
    }
}

}  // namespace

LightStore DiscoverLightStore(const Image& image, std::uint32_t managerTable, std::uint32_t setter) {
    std::set<std::pair<std::uint32_t, std::uint32_t>> stores;
    const std::vector<Insn> setterCode = FunctionCode(image, setter);
    for (const Insn& i : setterCode) {
        LightSetter thunk;
        if (i.opcode == 0xE9 && i.relative && ReadsAsManagerThunk(image, i.target, thunk)) stores.insert({thunk.manager, thunk.slot});
    }
    if (stores.size() != 1)
        throw std::runtime_error("the light manager's transform setter hands transforms on to " + std::to_string(stores.size()) +
                                 " stores; one was expected");
    LightStore s;
    s.store = stores.begin()->first;
    s.set = stores.begin()->second;

    const std::int64_t offset = TransformOffset(setterCode);
    if (!offset) throw std::runtime_error("the light manager's transform setter does not take every light's transform from one offset");

    std::size_t makers = 0, getters = 0;
    std::vector<Insn> maker;
    for (std::uint32_t slot = 0; slot < kManagerSlotReach && image.Has(managerTable + slot * 8ull, 8); ++slot) {
        std::uint64_t pointer;
        std::memcpy(&pointer, image.At(managerTable + slot * 8), 8);
        const std::uint64_t fn = pointer - image.PointersAt();
        if (pointer < image.PointersAt() || fn > 0xFFFFFFFFull || !image.Decode(static_cast<std::uint32_t>(fn))) break;
        std::vector<Insn> code = FunctionCode(image, static_cast<std::uint32_t>(fn));
        if (SplitsLightHandle(image, static_cast<std::uint32_t>(fn)) && ReturnsPast(code, offset)) {
            ++getters;
            s.transformOf = slot * 8;
        }
        const std::uint32_t setParent = ParentSlot(image, code, s.store);
        if (!setParent) continue;
        ++makers;
        s.create = slot * 8;
        s.setParent = setParent;
        maker = std::move(code);
    }
    if (makers != 1)
        throw std::runtime_error(std::to_string(makers) + " of the light manager's functions hang a light from the transform its description "
                                 "names; one was expected");

    if (getters != 1)
        throw std::runtime_error(std::to_string(getters) + " of the light manager's functions return where a light's transform handle is kept; "
                                 "one was expected");

    std::set<std::uint32_t> creates;
    for (const Insn& i : maker)
        if (IsCall(i)) KeptHandles(FunctionCode(image, i.target), s.store, creates);
    if (creates.size() != 1)
        throw std::runtime_error("making a light keeps a handle from " + std::to_string(creates.size()) +
                                 " of the transform store's functions; one was expected");
    s.createTransform = *creates.begin();
    return s;
}

Fades DiscoverFades(const Image& image) {
    Fades f;
    f.chimera = FadeBranch(image, "ClientChimeraOpacityComponent");
    f.decorator = FadeBranch(image, "EntityOpacityCameraChimeraDecorator");
    return f;
}

Player DiscoverPlayer(const Image& image) {
    Player p;
    FindPlayerChain(image, p);
    FindHeadBone(image, p);
    return p;
}

namespace {

// movaps xmm1, xmm`src`
bool IsXmm1From(const Insn& i, int src) {
    return !i.vex && i.map == 1 && i.opcode2 == 0x28 && i.rep == 0 && !i.opsize16 && i.has_modrm && i.mod == 3 && i.reg == 1 && i.rm == src;
}

// The slot field the function at `rva` stores xmm1 to, when that is all it does: ucomiss xmm1, [rcx + field]; a
// branch past the store; an or of the slot's flags; movss [rcx + field], xmm1; ret. -1 for any other function.
std::int64_t FloatSetterField(const Image& image, std::uint32_t rva) {
    const std::vector<Insn> code = image.DecodeRange(rva, rva + 0x20);
    if (code.size() < 5) return -1;
    const Insn& compare = code[0];
    if (!(!compare.vex && compare.map == 1 && compare.opcode2 == 0x2E && compare.rep == 0 && compare.reg == 1 && compare.IsMem(kRcx))) return -1;
    for (std::size_t k = 1; k < code.size() && k < 5; ++k) {
        const Insn& i = code[k];
        const bool store = !i.vex && i.map == 1 && i.opcode2 == 0x11 && i.rep == 0xF3 && i.reg == 1 && i.IsMem(kRcx) && i.disp == compare.disp;
        if (store) return k + 1 < code.size() && IsRet(code[k + 1]) ? compare.disp : -1;
        if (IsCall(i) || IsRet(i)) return -1;
    }
    return -1;
}

}  // namespace

Planes DiscoverPlanes(const Image& image, std::uint32_t setupView) {
    const auto part = image.PartOf(setupView);
    if (!part || part->first != setupView) throw std::runtime_error("the view setup " + Hex(setupView) + " has no unwind entry of its own");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    int desc = -1;
    for (const Insn& i : code) {
        if (IsCall(i)) break;
        if (desc < 0) desc = MovedFrom(i, kR9);
    }
    if (desc < 0) throw std::runtime_error("the view setup does not keep its description in a register before its first call");
    // The description float each xmm register was last loaded with, as the code runs straight down.
    std::map<int, std::uint32_t> loaded;
    struct Handed {
        std::uint32_t descOffset;
        int reg;
    };
    std::vector<Handed> handed;
    std::set<std::pair<int, int>> added;  // (to, from) of each addss between registers
    for (std::size_t k = 0; k < code.size(); ++k) {
        const Insn& i = code[k];
        if (IsMovssLoad(i) && i.IsMem(desc)) loaded[i.reg] = static_cast<std::uint32_t>(i.disp);
        if (!i.vex && i.map == 1 && i.opcode2 == 0x58 && i.rep == 0xF3 && i.has_modrm && i.mod == 3) added.insert({i.reg, i.rm});
        if (!IsCall(i)) continue;
        for (std::size_t j = k; j-- > 0 && k - j <= kArgReach;) {
            const Insn& arg = code[j];
            if (IsCall(arg)) break;
            for (const auto& [reg, offset] : loaded)
                if (IsXmm1From(arg, reg) && FloatSetterField(image, i.target) >= 0) handed.push_back({offset, reg});
        }
    }
    if (handed.size() != 2)
        throw std::runtime_error("expected the view setup to hand two description floats, each from a register, to setters that store one slot "
                                 "field, found " + std::to_string(handed.size()));
    if (!added.count({handed[1].reg, handed[0].reg}))
        throw std::runtime_error("the second description float the view setup hands on is not the one it adds the first into, so neither reads "
                                 "as the far plane");
    return {handed[0].descOffset, handed[1].descOffset};
}

QueueLoop DiscoverQueueLoop(const Image& image, std::uint32_t queueCall) {
    // The compiler splits the loop into parts, so the part holding the call need not be the one the function starts with.
    for (auto part = image.PartOf(queueCall); part; part = image.PartOf(part->first - 1)) {
        const auto whole = image.FunctionAt(part->first);
        if (!whole) continue;
        if (queueCall >= whole->second) break;
        const std::vector<std::uint32_t> calls = image.CallsTo(whole->first);
        if (calls.size() != 1)
            throw std::runtime_error("expected one call to the loop that queues the views, found " + std::to_string(calls.size()));
        return {whole->first, calls[0]};
    }
    throw std::runtime_error("the start of the loop that queues the views was not found");
}

std::uint32_t DiscoverTickCount(const Image& image) {
    std::vector<std::uint32_t> counts;
    for (const std::uint32_t ref : RefsToString(image, "MessageManagerQueue")) {
        const auto part = image.PartOf(ref);
        if (!part || !image.FunctionAt(part->first)) continue;
        std::optional<std::uint32_t> field;
        for (const Insn& i : image.DecodeRange(ref, part->second)) {
            if (i.opcode == 0x89 && !i.rex_w && i.HasMemory() && i.index == Insn::kNone && i.base != Insn::kRip && i.base != kRsp) {
                field = static_cast<std::uint32_t>(i.disp);
                break;
            }
        }
        if (!field) continue;
        for (const std::uint32_t call : image.CallsTo(part->first)) {
            // lea rcx, [rip + object] is 7 bytes.
            const auto object = image.Decode(call - 7);
            if (!object || object->opcode != 0x8D || !object->IsRipRelative() || object->reg != kRcx || object->rva + object->len != call) continue;
            const std::uint32_t count = object->RipTarget() + *field;
            if (image.InWritableData(count)) counts.push_back(count);
        }
    }
    if (counts.size() != 1)
        throw std::runtime_error("expected one static message manager counting the simulation's ticks, found " + std::to_string(counts.size()));
    return counts[0];
}

namespace {

// mov r64, [base + disp], nothing else in the operand.
bool IsLoad(const Insn& i, int reg, int base) { return i.opcode == 0x8B && i.map == 0 && i.rex_w && i.reg == reg && i.IsMem(base); }
bool IsStore(const Insn& i, int base, int reg) { return i.opcode == 0x89 && i.map == 0 && i.rex_w && i.reg == reg && i.IsMem(base); }
bool IsLeaOf(const Insn& i, int reg) { return IsLea(i) && i.reg == reg; }

// How far from the getter's call the world's constructor keeps its answer, and then writes itself into the worlds.
constexpr std::size_t kKeepManagerReach = 6;
constexpr std::size_t kWorldsReach = 24;

std::uint32_t One(const std::set<std::uint32_t>& found, const std::string& what) {
    if (found.size() != 1) throw std::runtime_error(std::to_string(found.size()) + " " + what + "; one was expected");
    return *found.begin();
}

// The caster's constructor: the one lea of its table followed by writes of just the 0 and the manager.
std::uint32_t CasterConstructor(const Image& image, std::uint32_t table) {
    std::set<std::uint32_t> found;
    for (const std::uint32_t at : image.LeasOfRax(table)) {
        bool zero = false, manager = false, returns = false;
        for (const Insn& i : image.DecodeRange(at, at + 0x20)) {
            if (IsRet(i)) {
                returns = true;
                break;
            }
            if (i.opcode == 0xC7 && !i.rex_w && i.IsMem(kRcx) && i.disp == 8 && i.imm == 0) zero = true;
            if (IsStore(i, kRcx, kRdx) && i.disp == 0x10) manager = true;
        }
        if (returns && zero && manager) found.insert(at);
    }
    return One(found, "functions make a GameWorldRayCaster from a query manager");
}

}  // namespace

// The check of the physics scene the cast looks in (discover.h Caster).
void FindScene(const Image& image, Caster& c) {
    std::uint64_t cast = 0;
    if (!image.Has(c.table + kCastSlot * 8ull, 8)) throw std::runtime_error("GameWorldRayCaster's table has no line cast");
    std::memcpy(&cast, image.At(c.table + kCastSlot * 8), 8);
    const std::vector<Insn> code = FunctionCode(image, static_cast<std::uint32_t>(cast - image.PointersAt()));
    std::uint32_t query = 0;
    bool manager = false;
    for (const Insn& i : code) {
        if (i.opcode == 0x8B && i.rex_w && i.reg == kRcx && i.HasMemory() && i.disp == 0x10) manager = true;
        if (manager && IsCall(i)) {
            query = i.target;
            break;
        }
    }
    if (query)
        for (const Insn& i : FunctionCode(image, query)) {
            if (i.opcode == 0x8B && !i.rex_w && i.reg == kRcx && i.IsMem(kRcx) && i.disp > 0) c.sceneIndex = static_cast<std::uint32_t>(i.disp);
            if (!IsCall(i)) continue;
            if (c.sceneIndex) c.scene = i.target;
            break;
        }
    if (!c.scene) throw std::runtime_error("the line cast does not ask for a physics scene first");
}

Caster DiscoverCaster(const Image& image) {
    constexpr char kName[] = "GameWorldRayCaster";
    Caster c;
    c.table = TableOf(image, ClassNamed(image, kName), kName);
    const std::uint32_t make = CasterConstructor(image, c.table);
    // The getter: call getter; mov rdx, rax; mov rcx, caster; call constructor.
    std::set<std::uint32_t> getters;
    for (const std::uint32_t call : image.CallsTo(make)) {
        std::vector<Insn> code;
        std::size_t k = 0;
        if (!CodeAround(image, call, code, k) || k < 3) continue;
        for (std::size_t j = k; j-- > 0 && k - j <= 3;) {
            if (!IsCall(code[j])) continue;
            if (IsMovRegReg(code[j + 1], kRdx, kRax)) getters.insert(code[j].target);
            break;
        }
    }
    const std::uint32_t getter = One(getters, "functions are asked for the query manager a GameWorldRayCaster is made from");
    std::set<std::pair<std::uint32_t, std::uint32_t>> worlds;
    for (const std::uint32_t call : image.CallsTo(getter)) {
        std::vector<Insn> code;
        std::size_t k = 0;
        if (!CodeAround(image, call, code, k)) continue;
        const Insn* keep = nullptr;
        for (std::size_t j = k + 1; j < code.size() && j <= k + kKeepManagerReach && !IsCall(code[j]); ++j)
            if (code[j].opcode == 0x89 && code[j].rex_w && code[j].reg == kRax && code[j].HasMemory() && code[j].index == Insn::kNone && code[j].disp > 0) {
                keep = &code[j];
                break;
            }
        if (!keep) continue;
        std::uint32_t table = 0;
        int tableReg = Insn::kNone;
        for (std::size_t j = k + 1; j < code.size() && j <= k + kWorldsReach; ++j) {
            const Insn& i = code[j];
            if (i.opcode == 0x8D && i.rex_w && i.IsRipRelative() && image.InWritableData(i.RipTarget())) {
                table = i.RipTarget();
                tableReg = i.reg;
            }
            if (table && i.opcode == 0x89 && i.rex_w && i.HasMemory() && i.base == tableReg && i.index != Insn::kNone && i.scale == 8 && i.reg == keep->base) {
                worlds.insert({table, static_cast<std::uint32_t>(keep->disp)});
                break;
            }
        }
    }
    if (worlds.size() != 1)
        throw std::runtime_error(std::to_string(worlds.size()) + " constructors keep the query manager and write themselves into a table of worlds; "
                                                                 "one was expected");
    c.worlds = worlds.begin()->first;
    c.manager = worlds.begin()->second;
    FindScene(image, c);
    return c;
}

Aim DiscoverAim(const Image& image) {
    constexpr char kName[] = "ClientBeyondCharacter";
    const std::uint32_t table = TableOf(image, ClassNamed(image, kName), kName);
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (std::uint32_t slot = 1; slot < kSlotReach && image.Has(table + slot * 8ull, 8); ++slot) {
        std::uint64_t pointer;
        std::memcpy(&pointer, image.At(table + slot * 8), 8);
        const std::uint64_t fn = pointer - image.PointersAt();
        if (pointer < image.PointersAt() || fn > 0xFFFFFFFFull || !image.Decode(static_cast<std::uint32_t>(fn))) break;
        const std::vector<Insn> code = FunctionCode(image, static_cast<std::uint32_t>(fn));
        for (std::size_t k = 0; k + 5 < code.size(); ++k) {
            const Insn& held = code[k];
            if (!(held.opcode == 0x8B && held.rex_w && held.reg == kRcx && held.HasMemory() && held.index == Insn::kNone && held.disp > 0)) continue;
            if (!IsTestSelf(code[k + 1], kRcx) || !IsJe(code[k + 2])) continue;
            if (!(IsLoad(code[k + 3], kRax, kRcx) && code[k + 3].disp == 0)) continue;
            const Insn& state = code[k + 4];
            const Insn& call = code[k + 5];
            // The character itself is in one register: the one it was read from, or rcx before the load.
            if (!(IsLeaOf(state, kRdx) && state.disp > held.disp)) continue;
            if (!(call.opcode == 0xFF && call.reg == 2 && call.IsMem(kRax) && call.disp > 0)) continue;
            if (held.base != state.base && !(held.base == kRcx && k > 0)) continue;
            found.insert({static_cast<std::uint32_t>(held.disp), static_cast<std::uint32_t>(state.disp)});
        }
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " places in " + kName + "'s table have what the character holds write its state into the "
                                                                "character; one was expected");
    return {found.begin()->first, found.begin()->second};
}

Alive DiscoverAlive(const Image& image) {
    const std::uint32_t client = ClassNamed(image, "ClientCharacterHealthComponent"), server = ClassNamed(image, "ServerCharacterHealthComponent");
    const auto functionsThatName = [&](std::uint32_t classInfo) {
        std::set<std::uint32_t> functions;
        for (const std::uint32_t ref : image.RipRefs(classInfo))
            if (const auto part = image.PartOf(ref); part && image.FunctionAt(part->first)) functions.insert(part->first);
        return functions;
    };
    // The lookup handed the ClassInfo `rva` in rdx, or 0.
    const auto lookup = [](const std::vector<Insn>& code, std::uint32_t rva) {
        for (std::size_t k = 0; k < code.size(); ++k) {
            const Insn& i = code[k];
            if (!(i.opcode == 0x8D && i.rex_w && i.reg == kRdx && i.IsRipRelative() && i.RipTarget() == rva)) continue;
            for (std::size_t j = k + 1; j < code.size() && j <= k + 2; ++j)
                if (IsCall(code[j])) return code[j].target;
        }
        return 0u;
    };
    const std::set<std::uint32_t> asksServer = functionsThatName(server);
    std::vector<Alive> found;
    for (const std::uint32_t fn : functionsThatName(client)) {
        if (!asksServer.count(fn)) continue;
        const std::vector<Insn> code = FunctionCode(image, fn);
        Alive a{lookup(code, client), client, 0};
        if (!a.find || a.find != lookup(code, server)) continue;
        for (const Insn& i : code)
            if (i.opcode == 0xFF && i.reg == 4 && i.IsMem(kRdx) && i.disp > 0) a.slot = static_cast<std::uint32_t>(i.disp);
        const std::vector<Insn> find = image.DecodeRange(a.find, a.find + 0x10);
        if (!find.empty() && IsLoad(find.front(), kRcx, kRcx) && find.front().disp > 0) a.parts = static_cast<std::uint32_t>(find.front().disp);
        if (a.slot && a.parts) found.push_back(a);
    }
    if (found.size() != 1) throw std::runtime_error(std::to_string(found.size()) + " functions ask an entity's health component whether it is alive; one was expected");
    return found.front();
}

Inputs DiscoverInputs(const Image& image) {
    const std::uint32_t character = ClassNamed(image, "CharacterEntity");
    std::set<std::uint32_t> found;
    for (const std::uint32_t ref : image.RipRefs(character)) {
        const auto part = image.PartOf(ref);
        if (!part || !image.FunctionAt(part->first)) continue;
        const std::vector<Insn> code = FunctionCode(image, part->first);
        bool action = false;
        for (const Insn& i : code) {
            if (i.opcode == 0x8B && !i.rex_w && i.reg == kRdx && i.HasMemory() && i.disp > 0) action = true;
            if (IsCall(i)) action = false;
            if (!action || !IsJmp(i) || image.PartOf(i.target) == part) continue;
            for (const Insn& c : image.DecodeRange(i.target, i.target + 0xA0)) {
                if (IsRet(c)) break;
                if (c.opcode == 0x3D && c.imm == kInputActions) found.insert(i.target);
            }
        }
    }
    return {One(found, "checks of a player's inputs are handed a CharacterEntity's player")};
}

Bones DiscoverBones(const Image& image, std::uint32_t getter) {
    const auto missing = [](const char* what) { return std::runtime_error(std::string("the head bone getter does not read as expected: ") + what); };
    Bones b;
    const std::vector<Insn> code = FunctionCode(image, getter);
    std::vector<std::size_t> calls;
    for (std::size_t k = 0; k < code.size(); ++k)
        if (IsCall(code[k])) calls.push_back(k);
    if (calls.size() != 3) throw missing("it makes other than three calls");
    b.findBone = code[calls[0]].target;
    std::set<std::uint32_t> adds;
    for (std::size_t k = 0; k < calls[0]; ++k) {
        const Insn& i = code[k];
        if (IsLoad(i, kRax, kRcx) && !b.maps) b.maps = static_cast<std::uint32_t>(i.disp);
        if (i.opcode == 0x80 && i.reg == 7 && i.IsMem(kRcx) && i.imm == 0) b.useFull = static_cast<std::uint32_t>(i.disp);
        if (i.opcode == 0x83 && !i.rex_w && i.reg == 7 && i.IsMem(kRcx) && i.imm == 1) b.level = static_cast<std::uint32_t>(i.disp);
        if (i.opcode == 0x83 && i.rex_w && i.mod == 3 && i.reg == 0 && i.rm == kRax) {
            // The jump past the second add comes right after the first: the full map's.
            if (k + 1 < calls[0] && IsJmp(code[k + 1])) b.mapFull = static_cast<std::uint32_t>(i.imm);
            else b.mapLevel = static_cast<std::uint32_t>(i.imm);
        }
    }
    if (!b.maps || !b.useFull || !b.level || !b.mapFull || !b.mapLevel) throw missing("where it finds a bone's index by name");
    for (std::size_t k = calls[0] + 1; k < calls[1] && !b.pose; ++k)
        if (code[k].opcode == 0x8B && code[k].rex_w && code[k].reg == kRcx && code[k].HasMemory() && code[k].base != kRsp && code[k].disp > 0)
            b.pose = static_cast<std::uint32_t>(code[k].disp);
    for (std::size_t k = calls[1] + 1; k < calls[2]; ++k)
        if (IsLeaOf(code[k], kRcx) && code[k].base != kRsp) b.published = static_cast<std::uint32_t>(code[k].disp);
    if (!b.pose || !b.published) throw missing("which pose it reads");

    const std::vector<Insn> world = FunctionCode(image, code[calls[1]].target);
    std::uint32_t compose = 0;
    for (std::size_t k = 0; k < world.size() && !compose; ++k) {
        if (IsLoad(world[k], kRdx, kRcx)) b.skeleton = static_cast<std::uint32_t>(world[k].disp);
        if (IsLoad(world[k], kRcx, kRcx)) b.locals = static_cast<std::uint32_t>(world[k].disp);
        if (b.skeleton && b.locals && IsCall(world[k])) compose = world[k].target;
    }
    if (!compose) throw missing("where a pose keeps its skeleton and its local transforms");

    // mov rcx, [rdx]; mov P, [rcx + parentsLevel]; ...; cmp [rdx + bones], eax; je; mov P, [rcx + parentsFull];
    // mov rax, [rdx + remap]; ...; mov r, [rax + bone * 4]; cmp r, -1
    const std::vector<Insn> walk = FunctionCode(image, compose);
    bool definition = false;
    for (std::size_t k = 0; k + 1 < walk.size() && !b.remap; ++k) {
        const Insn& i = walk[k];
        if (IsLoad(i, kRcx, kRdx) && i.disp == 0) definition = true;
        else if (definition && i.opcode == 0x8B && i.rex_w && i.IsMem(kRcx) && i.disp > 0) (b.parentsLevel ? b.parentsFull : b.parentsLevel) = static_cast<std::uint32_t>(i.disp);
        else if (i.opcode == 0x39 && !i.rex_w && i.reg == kRax && i.IsMem(kRdx) && i.disp > 0) b.bones = static_cast<std::uint32_t>(i.disp);
        else if (b.parentsFull && IsLoad(i, kRax, kRdx) && i.disp > 0) b.remap = static_cast<std::uint32_t>(i.disp);
    }
    if (!b.bones || !b.parentsLevel || !b.parentsFull || !b.remap) throw missing("how a skeleton keeps its parents and its places");

    std::set<std::uint32_t> publishers;
    for (const std::uint32_t at : image.LeasFrom(b.published, kRcx)) {
        std::vector<Insn> around;
        std::size_t k = 0;
        if (!CodeAround(image, at, around, k)) continue;
        const int bones = around[k].base;
        bool pose = false;
        const auto loadsPose = [&](const Insn& i) { return IsLoad(i, kRdx, bones) && i.disp == b.pose; };
        for (std::size_t j = k; j-- > 0 && k - j <= 4 && !IsCall(around[j]) && !around[j].relative;) pose = pose || loadsPose(around[j]);
        for (std::size_t j = k + 1; j < around.size() && j <= k + 6; ++j) {
            if (loadsPose(around[j])) pose = true;
            if (IsCall(around[j])) {
                if (pose) publishers.insert(around[j].target);
                break;
            }
            if (around[j].relative || IsRet(around[j])) break;
        }
    }
    b.publish = One(publishers, "functions are handed a finished pose and where its copy is kept");
    return b;
}

std::uint32_t DiscoverShape(const Image& image, const Found& f) {
    std::set<std::uint32_t> fields;
    for (const Insn& i : FunctionCode(image, f.fovSetter))
        if (!i.vex && i.map == 1 && i.opcode2 == 0x59 && i.rep == 0xF3 && i.HasMemory() && !i.IsRipRelative() && i.index == Insn::kNone && i.disp > 0)
            fields.insert(static_cast<std::uint32_t>(i.disp));
    const std::uint32_t field = One(fields, "fields of the slot are multiplied by in its FOV setter");
    const std::vector<Insn> code = FunctionCode(image, f.setupView);
    int desc = -1;
    for (const Insn& i : code) {
        if (IsCall(i)) break;
        if (desc < 0) desc = MovedFrom(i, kR9);
    }
    std::set<std::uint32_t> shapes;
    for (std::size_t k = 0; k < code.size(); ++k) {
        if (!IsCall(code[k])) continue;
        bool compares = false;
        for (const Insn& i : image.DecodeRange(code[k].target, code[k].target + 0x20))
            compares = compares || (!i.vex && i.map == 1 && i.opcode2 == 0x2E && i.rep == 0 && i.IsMem(kRcx) && i.disp == field);
        if (!compares) continue;
        for (std::size_t j = k; j-- > 0 && k - j <= kArgReach && !IsCall(code[j]);)
            if (IsMovssLoad(code[j]) && code[j].reg == 1 && code[j].IsMem(desc)) {
                shapes.insert(static_cast<std::uint32_t>(code[j].disp));
                break;
            }
    }
    return One(shapes, "description floats are handed to the setter of the slot's shape");
}

namespace {

bool IsPacked(const Insn& i, std::uint8_t opcode) { return !i.vex && i.map == 1 && i.opcode2 == opcode && i.rep == 0 && !i.opsize16; }

// Whether the function at `rva`, (matrix out, block), builds a block's matrix from its fields at `position`.
bool BuildsBlockMatrix(const Image& image, std::uint32_t rva, std::uint32_t position) {
    std::set<std::uint32_t> loads;
    std::vector<std::uint32_t> adds;
    for (const Insn& i : image.DecodeRange(rva, rva + 0x100)) {
        if (IsRet(i)) break;
        if (IsCall(i)) return false;
        if (!i.IsMem(kRdx)) continue;
        if (IsPacked(i, 0x10)) loads.insert(static_cast<std::uint32_t>(i.disp));
        if (IsPacked(i, 0x58)) adds.push_back(static_cast<std::uint32_t>(i.disp));
    }
    return loads == std::set<std::uint32_t>{position + 0x10, position + 0x20, position + 0x30, position + kBlockPivot} &&
           adds == std::vector<std::uint32_t>{position + 0x40, position};
}

}  // namespace

BlockDraw DiscoverBlockDraw(const Image& image) {
    // movups xmm0, [rax]; mulps xmm0, [block + colour]
    constexpr std::uint8_t kTint[] = {0x0F, 0x10, 0x00, 0x0F, 0x59};
    constexpr std::uint32_t kColour = 0x70;
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const std::uint32_t at : image.FindInCode(kTint, sizeof kTint)) {
        const auto mul = image.Decode(at + 3);
        if (!mul || !IsPacked(*mul, 0x59) || !mul->HasMemory() || mul->IsRipRelative() || mul->index != Insn::kNone || mul->disp <= static_cast<int>(kColour)) continue;
        const int block = mul->base;
        const auto position = static_cast<std::uint32_t>(mul->disp) - kColour;
        const auto part = image.PartOf(at);
        if (!part || !image.FunctionAt(part->first)) continue;
        const std::vector<Insn> code = FunctionCode(image, part->first);
        int place = -1;
        bool isBlock = false, tested = false, placed = false, screen = false, parent = false, built = false;
        for (const Insn& i : code) {
            if (place < 0) place = MovedFrom(i, kR9);
            if (MovedFrom(i, kRdx) == block) isBlock = true;
            if (i.opcode == 0x80 && i.reg == 7 && i.IsMem(block) && i.disp == position + kColour + 0x10 && i.imm == 0) tested = true;
            if (i.opcode == 0x83 && i.reg == 7 && i.IsMem(block) && i.disp == position + kBlockPlacedAlone && i.imm == 0) placed = true;
            if (place >= 0 && i.opcode == 0x8B && i.rex_w && i.IsMem(place)) {
                screen = screen || i.disp == kPlaceScreen;
                parent = parent || i.disp == kPlaceParent;
            }
            if (IsCall(i) && !built) built = BuildsBlockMatrix(image, i.target, position);
        }
        if (isBlock && tested && placed && screen && parent && built) found.insert({part->first, position});
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " functions draw a block of the interface; one was expected");
    return {found.begin()->first, found.begin()->second};
}

Found Discover(const Image& image) {
    Found f;
    FindViewSetup(image, f);
    FindSecondTransform(image, f);
    f.setupCallers = static_cast<std::uint32_t>(image.CallsTo(f.setupView).size());
    FindFov(image, f);
    FindClock(image, f);
    return f;
}

}  // namespace uht::frostbite::found
