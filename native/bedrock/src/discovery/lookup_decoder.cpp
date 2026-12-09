// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lookup_decoder.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>
#include <vector>

#include "code_bytes.h"

namespace uht::bedrock::discovery {
namespace {

// How far after a component's hash its inline packed page lookup may start,
// and how far after that the element's scale may be.
constexpr std::size_t kStrideWindow = 0x100;
constexpr std::size_t kScaleWindow = 0x30;

struct Prefixed {
    unsigned Rex;
    std::size_t Opcode;
};

// The caller keeps at + 1 within the code.
Prefixed Rex(const unsigned char* code, std::size_t at) {
    return (code[at] & 0xF0) == 0x40 ? Prefixed{code[at], at + 1} : Prefixed{0, at};
}

unsigned RmOf(unsigned char modrm, unsigned rex) { return (modrm & 7u) | ((rex & 1u) << 3); }
unsigned RegOf(unsigned char modrm, unsigned rex) { return ((modrm >> 3) & 7u) | (((rex >> 2) & 1u) << 3); }

// `op reg, imm8` in group 2 (C1 /ext ib) at `at`, `length` bytes with the REX.
bool ShiftAt(const unsigned char* code, std::size_t at, std::size_t length, unsigned ext, unsigned reg,
             std::uint32_t count) {
    const auto [rex, op] = Rex(code, at);
    return op - at + 3 == length && code[op] == 0xC1 && (code[op + 1] & 0xF8u) == (0xC0u | (ext << 3)) &&
           RmOf(code[op + 1], rex) == reg && code[op + 2] == count;
}

// The source of the register move into `dst` that ends at `end`, if there is
// one. A move read with and without the byte before it as its REX must name
// the same source, or the register is not known.
std::optional<unsigned> CopiedInto(const unsigned char* code, std::size_t end, unsigned dst) {
    std::optional<unsigned> source;
    for (const std::size_t length : {std::size_t{2}, std::size_t{3}}) {
        if (end < length) {
            continue;
        }
        const auto [rex, op] = Rex(code, end - length);
        if (op - (end - length) + 2 != length || (code[op + 1] & 0xC0) != 0xC0) {
            continue;
        }
        std::optional<unsigned> read;
        if (code[op] == 0x89 && RmOf(code[op + 1], rex) == dst) {
            read = RegOf(code[op + 1], rex);
        } else if (code[op] == 0x8B && RegOf(code[op + 1], rex) == dst) {
            read = RmOf(code[op + 1], rex);
        }
        if (!read) {
            continue;
        }
        if (source && *source != *read) {
            return std::nullopt;
        }
        source = read;
    }
    return source;
}

// Whether the opcode at `op` takes a ModRM that can address memory: the moves,
// arithmetic and SSE forms an element access compiles to. The caller keeps
// op + 1 within the code.
bool TakesModRm(const unsigned char* code, std::size_t op) {
    const unsigned char o = code[op];
    if (o == 0x0F) {
        const unsigned char o2 = code[op + 1];
        return (o2 >= 0x10 && o2 <= 0x17) || (o2 >= 0x28 && o2 <= 0x2F) || (o2 >= 0x40 && o2 <= 0x4F) ||
               (o2 >= 0x51 && o2 <= 0x7F) || o2 == 0xAF || o2 == 0xB6 || o2 == 0xB7 || o2 == 0xBE || o2 == 0xBF;
    }
    return (o < 0x40 && (o & 7) < 4) || o == 0x63 || o == 0x69 || o == 0x6B || (o >= 0x80 && o <= 0x8B) ||
           o == 0xC6 || o == 0xC7 || o == 0xF6 || o == 0xF7 || o == 0xFE || o == 0xFF;
}

// The scale the instruction at `at` puts on `index`: shl index, n, imul r,
// index, n, a memory operand with index in its SIB byte, or
// lea r, [index + index*s] then shl r, n. Which one the compiler picks turns on
// the size alone. 0 for anything else, another lea or an operand with the index as
// its own base among them, since those multiply the index further rather than
// address the element.
std::uint32_t ScaleOf(const unsigned char* code, std::size_t available, std::size_t at, unsigned index) {
    if (at >= available) {
        return 0;
    }
    const auto shl = Rex(code, at);
    if (shl.Opcode + 3 <= available && code[shl.Opcode] == 0xC1 && (code[shl.Opcode + 1] & 0xF8) == 0xE0 &&
        RmOf(code[shl.Opcode + 1], shl.Rex) == index) {
        return code[shl.Opcode + 2] < 32 ? 1u << code[shl.Opcode + 2] : 0;
    }
    if (shl.Opcode + 3 <= available && (code[shl.Opcode] == 0x69 || code[shl.Opcode] == 0x6B) &&
        (code[shl.Opcode + 1] & 0xC0) == 0xC0 && RmOf(code[shl.Opcode + 1], shl.Rex) == index) {
        if (code[shl.Opcode] == 0x6B) {
            return code[shl.Opcode + 2] < 0x80 ? code[shl.Opcode + 2] : 0;
        }
        const std::uint32_t size = shl.Opcode + 6 <= available ? Read32(code + shl.Opcode + 2) : 0;
        return size < 0x80000000u ? size : 0;
    }
    if (shl.Opcode + 3 <= available && code[shl.Opcode] == 0x8D && (code[shl.Opcode + 1] & 0xC7) == 0x04) {
        const unsigned char sib = code[shl.Opcode + 2];
        const unsigned sibIndex = ((sib >> 3) & 7u) | (((shl.Rex >> 1) & 1u) << 3);
        const unsigned sibBase = (sib & 7u) | ((shl.Rex & 1u) << 3);
        if ((sib & 7u) == 5 || (sib >> 6) == 0 || sibIndex != index || sibBase != index) {
            return 0;
        }
        const unsigned scaled = RegOf(code[shl.Opcode + 1], shl.Rex);
        if (shl.Opcode + 3 >= available) {
            return 0;
        }
        const auto then = Rex(code, shl.Opcode + 3);
        if (then.Opcode + 3 > available || code[then.Opcode] != 0xC1 || (code[then.Opcode + 1] & 0xF8) != 0xE0 ||
            RmOf(code[then.Opcode + 1], then.Rex) != scaled || code[then.Opcode + 2] >= 28) {
            return 0;
        }
        return (1u + (1u << (sib >> 6))) << code[then.Opcode + 2];
    }
    std::size_t p = at;
    if (code[p] == 0xF2 || code[p] == 0xF3 || code[p] == 0x66) {
        ++p;
    }
    if (p >= available) {
        return 0;
    }
    const auto [rex, op] = Rex(code, p);
    const std::size_t modrm = op + (op < available && code[op] == 0x0F ? 2 : 1);
    if (modrm + 2 > available || !TakesModRm(code, op) || (code[modrm] >> 6) == 3 || (code[modrm] & 7) != 4) {
        return 0;
    }
    const unsigned char sib = code[modrm + 1];
    const unsigned sibIndex = ((sib >> 3) & 7u) | (((rex >> 1) & 1u) << 3);
    const unsigned sibBase = (sib & 7u) | ((rex & 1u) << 3);
    return sibIndex == index && sibBase != index ? 1u << (sib >> 6) : 0;
}

// Whether a `cmp dword [... + entryHash], imm32` starts at `at`, the compare
// of a pool entry's hash against a component's. Its immediate in `imm`.
bool ChainCompare(const unsigned char* code, std::size_t available, std::size_t at, std::uint32_t entryHash,
                  std::uint32_t& imm) {
    if (at + 8 <= available && code[at] == 0x81 && code[at + 1] == 0x7C && code[at + 3] == entryHash) {
        imm = Read32(code + at + 4);
        return true;
    }
    if (at + 7 <= available && code[at] == 0x81 && (code[at + 1] & 0xF8) == 0x78 && (code[at + 1] & 7) != 4 &&
        code[at + 2] == entryHash) {
        imm = Read32(code + at + 3);
        return true;
    }
    return false;
}

// Whether a call starts at `at`: FF /2 through any operand, or E8 rel32 unless
// that E8 is the ModRM of the walk's own shr eax, n (C1 E8 n).
bool CallAt(const unsigned char* code, std::size_t available, std::size_t at, const EntityLayout& walk) {
    if (at + 2 <= available && code[at] == 0xFF && (code[at + 1] & 0x38) == 0x10) {
        return true;
    }
    if (at + 5 > available || code[at] != 0xE8) {
        return false;
    }
    return !(at > 0 && code[at - 1] == 0xC1 && (code[at + 1] == walk.SparseShift || code[at + 1] == walk.PackedShift));
}

// How far before the entry compare the bucket lookup may start, how far after
// it the entry's pool is loaded, how far after that the pool's pages are, and
// how far past the packed pages the masks may run.
constexpr std::size_t kBucketWindow = 0x60;
constexpr std::size_t kEntryWindow = 0x20;
constexpr std::size_t kPageWindow = 0x80;
constexpr std::size_t kMaskTail = 0x30;

// One instruction of the shapes a lookup is read from.
struct Insn {
    enum class Kind { Load, Sub, Add, CmpMem, Lea8, Shl64, And32, And8, Shr32, Cmp32 };
    Kind What = Kind::Load;
    std::size_t At = 0;
    std::size_t End = 0;
    // Load: mov Reg, [Base + Imm]. CmpMem: cmp [Base + Imm], Reg. Sub and Add:
    // op Rm, Reg. Lea8: lea Reg, [Base + Rm*8]. The shifts and the 32-bit ops
    // on an immediate: op Rm, Imm.
    unsigned Reg = 0;
    unsigned Base = 0;
    unsigned Rm = 0;
    std::uint32_t Imm = 0;
};

// The instruction of one of those shapes that starts at `at` and ends by `end`.
std::optional<Insn> DecodeAt(const unsigned char* code, std::size_t end, std::size_t at) {
    const unsigned rex = (code[at] & 0xF0) == 0x40 ? code[at] : 0;
    const std::size_t op = rex != 0 ? at + 1 : at;
    const bool wide = (rex & 8u) != 0;
    if (op + 2 > end) return std::nullopt;
    const unsigned char o = code[op];
    Insn insn;
    insn.At = at;
    if (!wide && (o == 0x25 || o == 0x3D) && op + 5 <= end) {
        insn.What = o == 0x25 ? Insn::Kind::And32 : Insn::Kind::Cmp32;
        insn.Imm = Read32(code + op + 1);
        insn.End = op + 5;
        return insn;
    }
    const unsigned char modrm = code[op + 1];
    const unsigned mod = modrm >> 6;
    insn.Reg = RegOf(modrm, rex);
    insn.Rm = RmOf(modrm, rex);
    if (wide && (o == 0x8B || o == 0x39) && (mod == 1 || mod == 2) && (modrm & 7) != 4) {
        const std::size_t size = mod == 1 ? 1 : 4;
        if (op + 2 + size > end) return std::nullopt;
        insn.What = o == 0x8B ? Insn::Kind::Load : Insn::Kind::CmpMem;
        insn.Base = insn.Rm;
        insn.Imm = mod == 1 ? code[op + 2] : Read32(code + op + 2);
        if (insn.Imm >= (mod == 1 ? 0x80u : 0x80000000u)) return std::nullopt;
        insn.End = op + 2 + size;
        return insn;
    }
    if (wide && (o == 0x29 || o == 0x01) && mod == 3) {
        insn.What = o == 0x29 ? Insn::Kind::Sub : Insn::Kind::Add;
        insn.End = op + 2;
        return insn;
    }
    if (wide && o == 0x8D && mod == 0 && (modrm & 7) == 4 && op + 3 <= end) {
        const unsigned char sib = code[op + 2];
        if ((sib >> 6) != 3 || (sib & 7) == 5) return std::nullopt;
        insn.What = Insn::Kind::Lea8;
        insn.Base = (sib & 7u) | ((rex & 1u) << 3);
        insn.Rm = ((sib >> 3) & 7u) | (((rex >> 1) & 1u) << 3);
        insn.End = op + 3;
        return insn;
    }
    if (mod != 3) return std::nullopt;
    const unsigned ext = (modrm >> 3) & 7u;
    if (o == 0xC1 && op + 3 <= end && ((wide && ext == 4) || (!wide && ext == 5))) {
        insn.What = wide ? Insn::Kind::Shl64 : Insn::Kind::Shr32;
        insn.Imm = code[op + 2];
        insn.End = op + 3;
        return insn;
    }
    if (wide) return std::nullopt;
    if (o == 0x81 && (ext == 4 || ext == 7) && op + 6 <= end) {
        insn.What = ext == 4 ? Insn::Kind::And32 : Insn::Kind::Cmp32;
        insn.Imm = Read32(code + op + 2);
        insn.End = op + 6;
        return insn;
    }
    if (o == 0x83 && ext == 4 && op + 3 <= end) {
        insn.What = Insn::Kind::And8;
        insn.Imm = code[op + 2];
        insn.End = op + 3;
        return insn;
    }
    return std::nullopt;
}

// Every instruction of those shapes in [from, to), read from the front: one
// that decodes is stepped over whole, anything else a byte at a time.
std::vector<Insn> DecodeRun(const unsigned char* code, std::size_t from, std::size_t to) {
    std::vector<Insn> run;
    for (std::size_t at = from; at < to;) {
        const auto insn = DecodeAt(code, to, at);
        if (!insn) {
            ++at;
            continue;
        }
        run.push_back(*insn);
        at = insn->End;
    }
    return run;
}

bool IsLowMask(std::uint32_t value) { return value != 0 && (value & (value + 1)) == 0; }

// The highest version-xor-slot a live entity has, from cmp r32, imm and the
// jump on it that follows: ja or jbe keep the immediate, jae or jb mean one
// less. Nothing for any other jump.
std::optional<std::uint32_t> LiveLimitOf(const unsigned char* code, std::size_t available, const Insn& compare) {
    const std::size_t at = compare.End;
    unsigned condition;
    if (at < available && code[at] >= 0x70 && code[at] <= 0x7F) {
        condition = code[at] & 0xFu;
    } else if (at + 1 < available && code[at] == 0x0F && code[at + 1] >= 0x80 && code[at + 1] <= 0x8F) {
        condition = code[at + 1] & 0xFu;
    } else {
        return std::nullopt;
    }
    if (condition == 0x7 || condition == 0x6) return compare.Imm;
    if ((condition == 0x3 || condition == 0x2) && compare.Imm != 0) return compare.Imm - 1;
    return std::nullopt;
}

}  // namespace

std::uint32_t DecodeComponentStride(const unsigned char* code, std::size_t available, std::size_t hashAt,
                                    const EntityLayout& walk) {
    if (hashAt < 3 || hashAt + 4 > available) {
        return 0;
    }
    const std::uint32_t hash = Read32(code + hashAt);
    std::uint32_t compared = 0;
    if (!((ChainCompare(code, hashAt + 4, hashAt - 3, walk.EntryHash, compared) ||
           (hashAt >= 4 && ChainCompare(code, hashAt + 4, hashAt - 4, walk.EntryHash, compared))) &&
          compared == hash)) {
        return 0;
    }
    const auto anotherLookup = [&](std::size_t at) {
        std::uint32_t imm = 0;
        return CallAt(code, available, at, walk) ||
               (ChainCompare(code, available, at, walk.EntryHash, imm) && imm != hash);
    };
    const std::size_t start = hashAt + 4;
    for (std::size_t at = start; at < start + kStrideWindow && at + 7 <= available; ++at) {
        if (anotherLookup(at)) {
            return 0;
        }
        const auto [rex, op] = Rex(code, at);
        unsigned page;
        std::size_t after;
        std::uint32_t pages;
        if (code[op] == 0x81 && (code[op + 1] & 0xF8) == 0xE0) {
            page = RmOf(code[op + 1], rex);
            pages = Read32(code + op + 2);
            after = op + 6;
        } else if (code[op] == 0x25) {
            page = 0;
            pages = Read32(code + op + 1);
            after = op + 5;
        } else {
            continue;
        }
        // The page index is shifted down and then masked, or masked in place
        // and shifted down after.
        const bool maskedFirst = pages == walk.PackedPages << walk.PackedShift;
        if (pages != walk.PackedPages && !maskedFirst) {
            continue;
        }
        std::optional<unsigned> slot;
        if (maskedFirst) {
            slot = CopiedInto(code, at, page);
        } else {
            for (const std::size_t length : {std::size_t{3}, std::size_t{4}}) {
                if (at >= length && ShiftAt(code, at - length, length, 5, page, walk.PackedShift)) {
                    slot = CopiedInto(code, at - length, page);
                    break;
                }
            }
        }
        if (!slot) {
            return 0;
        }
        bool shiftPending = maskedFirst;
        for (std::size_t k = after; k < after + kScaleWindow && k + 4 <= available; ++k) {
            if (anotherLookup(k)) {
                return 0;
            }
            if (shiftPending && (ShiftAt(code, k, 3, 5, page, walk.PackedShift) ||
                                 ShiftAt(code, k, 4, 5, page, walk.PackedShift))) {
                shiftPending = false;
            }
            const auto mask = Rex(code, k);
            if (code[mask.Opcode] == 0x83 && (code[mask.Opcode + 1] & 0xF8) == 0xE0 &&
                code[mask.Opcode + 2] == walk.PackedMask && RmOf(code[mask.Opcode + 1], mask.Rex) == *slot) {
                return shiftPending ? 0 : ScaleOf(code, available, mask.Opcode + 3, *slot);
            }
        }
        return 0;
    }
    return 0;
}

bool LooksUpElement(const unsigned char* code, std::size_t available, std::size_t hashAt) {
    if (hashAt < 4 || hashAt + 4 > available) {
        return false;
    }
    const unsigned char* const p = code + hashAt;
    const bool withIndex = p[-4] == 0x81 && p[-3] == 0x7C;
    const bool baseOnly = p[-3] == 0x81 && (p[-2] & 0xF8) == 0x78 && p[-2] != 0x7C;
    if (!withIndex && !baseOnly) {
        return false;
    }
    // A page holds at least 16 elements.
    constexpr std::uint32_t kSmallestIndexMask = 0xF;
    for (const Insn& insn : DecodeRun(code, hashAt + 4, std::min(available, hashAt + 4 + kStrideWindow))) {
        if (insn.What == Insn::Kind::And8 && IsLowMask(insn.Imm) && insn.Imm >= kSmallestIndexMask) {
            return true;
        }
    }
    return false;
}

std::optional<WalkDifference> RegistryDifference(const EntityLayout& a, const EntityLayout& b) {
    static constexpr struct {
        const char* Name;
        std::uint32_t EntityLayout::*Field;
    } kFromBuckets[] = {{"bucket array end, from the bucket array", &EntityLayout::BucketsEnd},
                        {"pool entries, from the bucket array", &EntityLayout::Pools},
                        {"pool entries end, from the bucket array", &EntityLayout::PoolsEnd}};
    for (const auto& field : kFromBuckets) {
        const std::uint32_t fromA = a.*field.Field - a.Buckets;
        const std::uint32_t fromB = b.*field.Field - b.Buckets;
        if (fromA != fromB) return WalkDifference{field.Name, fromA, fromB};
    }
    static constexpr struct {
        const char* Name;
        std::uint32_t EntityLayout::*Field;
    } kFields[] = {{"pool entry shift", &EntityLayout::EntryShift},
                   {"pool entry hash", &EntityLayout::EntryHash},
                   {"pool entry pool", &EntityLayout::EntryPool},
                   {"entity mask", &EntityLayout::EntityMask},
                   {"version mask", &EntityLayout::VersionMask},
                   {"live limit", &EntityLayout::LiveLimit},
                   {"sparse pages", &EntityLayout::Sparse},
                   {"sparse pages end", &EntityLayout::SparseEnd},
                   {"sparse shift", &EntityLayout::SparseShift},
                   {"sparse mask", &EntityLayout::SparseMask},
                   {"packed pages", &EntityLayout::Packed},
                   {"packed shift", &EntityLayout::PackedShift},
                   {"packed page mask", &EntityLayout::PackedPages},
                   {"packed index mask", &EntityLayout::PackedMask}};
    for (const auto& field : kFields) {
        if (a.*field.Field != b.*field.Field) return WalkDifference{field.Name, a.*field.Field, b.*field.Field};
    }
    return std::nullopt;
}

std::optional<LookupRead> DecodeLookupWalk(const unsigned char* code, std::size_t available, std::size_t hashAt,
                                           const char*& why) {
    why = nullptr;
    if (hashAt < 5 || hashAt + 4 > available) return std::nullopt;
    const std::uint32_t hash = Read32(code + hashAt);
    const std::size_t cmpAt = hashAt - 4;
    const unsigned char sib = code[cmpAt + 2];
    if (code[cmpAt] != 0x81 || code[cmpAt + 1] != 0x7C || (sib >> 6) != 0 || (sib & 7) == 5 ||
        code[cmpAt + 3] >= 0x80) {
        return std::nullopt;
    }
    const unsigned rex = (code[cmpAt - 1] & 0xF0) == 0x40 ? code[cmpAt - 1] : 0;
    const std::size_t compareStart = rex != 0 ? cmpAt - 1 : cmpAt;
    const unsigned sibBase = (sib & 7u) | ((rex & 1u) << 3);
    const unsigned sibIndex = ((sib >> 3) & 7u) | (((rex >> 1) & 1u) << 3);
    LookupRead read;
    EntityLayout& walk = read.Walk;
    walk.EntryHash = code[cmpAt + 3];

    // The bucket vector's begin and end loaded from the registry and their
    // difference masked with the hash to pick a bucket, then the pools loaded
    // and the index shifted by EntryShift, ahead of the compare on the entry.
    const std::vector<Insn> before =
        DecodeRun(code, compareStart > kBucketWindow ? compareStart - kBucketWindow : 0, compareStart);
    std::size_t bucket = before.size();
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].What == Insn::Kind::And32 && before[i].Imm == hash) bucket = i;
    }
    if (bucket == before.size()) {
        why = "no and of the bucket count by the hash before the entry compare";
        return std::nullopt;
    }
    const unsigned e = before[bucket].Rm;
    std::optional<Insn> lea, buckets, bucketsEnd, sub, pools, shl;
    for (std::size_t i = bucket + 1; i < before.size() && !lea; ++i) {
        if (before[i].What == Insn::Kind::Lea8 && before[i].Rm == e) lea = before[i];
    }
    if (!lea) {
        why = "the bucket is not taken as lea x, [buckets + index*8] after the and";
        return std::nullopt;
    }
    for (std::size_t i = 0; i < bucket; ++i) {
        const Insn& insn = before[i];
        if (insn.What == Insn::Kind::Load && insn.Reg == lea->Base) buckets = insn;
        if (insn.What == Insn::Kind::Load && insn.Reg == e) bucketsEnd = insn;
        if (insn.What == Insn::Kind::Sub && insn.Rm == e && insn.Reg == lea->Base) sub = insn;
    }
    if (!buckets || !bucketsEnd || !sub || buckets->Base != bucketsEnd->Base || sub->At < buckets->End ||
        sub->At < bucketsEnd->End) {
        why = "the bucket array and its end are not loaded from one object and subtracted before the and";
        return std::nullopt;
    }
    const unsigned registry = buckets->Base;
    for (std::size_t i = bucket + 1; i < before.size(); ++i) {
        const Insn& insn = before[i];
        if (insn.What == Insn::Kind::Load && insn.Base == registry && insn.At >= lea->End) pools = insn;
        if (insn.What == Insn::Kind::Shl64 && insn.At >= lea->End) shl = insn;
    }
    if (!pools || !shl ||
        !((pools->Reg == sibBase && shl->Rm == sibIndex) || (pools->Reg == sibIndex && shl->Rm == sibBase))) {
        why = "the entry compare is not on the pool entries, loaded after the bucket, plus the index shifted there";
        return std::nullopt;
    }
    const unsigned entries = pools->Reg;
    const unsigned index = shl->Rm;
    walk.Buckets = buckets->Imm;
    walk.BucketsEnd = bucketsEnd->Imm;
    walk.Pools = pools->Imm;
    walk.EntryShift = shl->Imm;

    // add entries, index; cmp [r + PoolsEnd], entries; mov pool, [entries + EntryPool].
    const std::vector<Insn> after = DecodeRun(code, hashAt + 4, std::min(available, hashAt + 4 + kEntryWindow));
    std::optional<Insn> add, end, entry;
    for (const Insn& insn : after) {
        if (!add && insn.What == Insn::Kind::Add && insn.Rm == entries && insn.Reg == index) {
            add = insn;
        } else if (add && !end && insn.What == Insn::Kind::CmpMem && insn.Base == registry && insn.Reg == entries) {
            end = insn;
        } else if (end && !entry && insn.What == Insn::Kind::Load && insn.Base == entries) {
            entry = insn;
        }
    }
    if (!entry) {
        why = "the compare is not followed by an add of the entry, a check against the entries' end and its pool";
        return std::nullopt;
    }
    walk.PoolsEnd = end->Imm;
    walk.EntryPool = entry->Imm;
    const unsigned pool = entry->Reg;

    // The pool's sparse pages loaded with their end and their difference
    // taken, then the packed pages loaded from the pool.
    const std::vector<Insn> pages = DecodeRun(code, entry->End, std::min(available, entry->End + kPageWindow));
    std::optional<Insn> packed;
    bool sparse = false;
    for (std::size_t i = 0; i + 2 < pages.size() && !sparse; ++i) {
        const Insn& first = pages[i];
        const Insn& second = pages[i + 1];
        const Insn& difference = pages[i + 2];
        if (first.What != Insn::Kind::Load || first.Base != pool || second.What != Insn::Kind::Load ||
            second.Base != pool || second.At != first.End || difference.What != Insn::Kind::Sub ||
            difference.Rm != second.Reg || difference.Reg != first.Reg) {
            continue;
        }
        sparse = true;
        walk.Sparse = first.Imm;
        walk.SparseEnd = second.Imm;
        for (std::size_t k = i + 3; k < pages.size() && !packed; ++k) {
            if (pages[k].What == Insn::Kind::Load && pages[k].Base == pool && pages[k].Imm != walk.Sparse &&
                pages[k].Imm != walk.SparseEnd) {
                packed = pages[k];
            }
        }
    }
    if (!sparse || !packed) {
        why = "the pool's sparse pages and their end, then its packed pages, are not loaded after the entry";
        return std::nullopt;
    }
    walk.Packed = packed->Imm;

    // The masks, shifts and the live compare, from the pool load to the packed
    // index mask (the first and r32, imm8 low mask after the packed pages),
    // told apart by how they relate.
    std::set<std::uint32_t> ands, shifts, limits;
    std::size_t compares = 0;
    std::optional<std::uint32_t> indexMask;
    for (const Insn& insn : DecodeRun(code, entry->End, std::min(available, packed->End + kMaskTail))) {
        if (insn.What == Insn::Kind::And32) ands.insert(insn.Imm);
        if (insn.What == Insn::Kind::Shr32) shifts.insert(insn.Imm);
        if (insn.What == Insn::Kind::Cmp32) {
            ++compares;
            if (const auto limit = LiveLimitOf(code, available, insn)) limits.insert(*limit);
        }
        if (insn.What == Insn::Kind::And8 && IsLowMask(insn.Imm) && insn.At >= packed->End) {
            indexMask = insn.Imm;
            break;
        }
    }
    std::vector<std::uint32_t> entityMasks, sparseShifts;
    for (const std::uint32_t mask : ands) {
        if (IsLowMask(mask) && ands.count(~mask) != 0) entityMasks.push_back(mask);
    }
    if (entityMasks.size() != 1) {
        why = "the entity mask with its complement does not read one way";
        return std::nullopt;
    }
    if (compares != 1 || limits.size() != 1) {
        why = "the live compare with its jump does not read one way";
        return std::nullopt;
    }
    walk.EntityMask = entityMasks.front();
    walk.VersionMask = ~walk.EntityMask;
    walk.LiveLimit = *limits.begin();
    for (const std::uint32_t shift : shifts) {
        if (shift < 32 && ands.count((1u << shift) - 1) != 0) sparseShifts.push_back(shift);
    }
    if (sparseShifts.size() != 1) {
        why = "the sparse page shift with its mask does not read one way";
        return std::nullopt;
    }
    if (!indexMask) {
        why = "no packed index mask follows the packed pages";
        return std::nullopt;
    }
    walk.SparseShift = sparseShifts.front();
    walk.SparseMask = (1u << walk.SparseShift) - 1;
    walk.PackedMask = *indexMask;
    // The packed page index is the entity's bits above the index mask, shifted
    // down once; of the shifts that fit, the one the lookup decodes with.
    const std::uint32_t pageBits = walk.EntityMask & ~walk.PackedMask;
    std::optional<LookupRead> packedRead;
    for (const std::uint32_t shift : shifts) {
        if (shift == walk.SparseShift || shift >= 32 ||
            (ands.count(pageBits >> shift) == 0 && ands.count(pageBits) == 0)) {
            continue;
        }
        LookupRead tried = read;
        tried.Walk.PackedShift = shift;
        tried.Walk.PackedPages = pageBits >> shift;
        tried.Bytes = DecodeComponentStride(code, available, hashAt, tried.Walk);
        if (tried.Bytes == 0) continue;
        if (packedRead) {
            why = "the packed page lookup decodes with two shifts";
            return std::nullopt;
        }
        packedRead = tried;
    }
    if (!packedRead) {
        why = "the packed page lookup does not read as the entity's bits above the index mask, shifted down and "
              "scaled by the component's size";
        return std::nullopt;
    }
    return packedRead;
}

}  // namespace uht::bedrock::discovery