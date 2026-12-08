// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hit_layout.h"

#include <algorithm>

#include "cameraunlock/logging/file_log.h"
#include "code_bytes.h"

namespace uht::bedrock::discovery {
namespace {

namespace log = cameraunlock::logging;

constexpr unsigned kMovLoad = 0x8B;
constexpr unsigned kMovStore = 0x89;
constexpr unsigned kMovImm32 = 0xC7;
constexpr unsigned kMovImm8 = 0xC6;
constexpr unsigned kMovlps = 0x0F13;
constexpr unsigned kMovss = 0x0F11;
constexpr unsigned kRax = 0;
constexpr unsigned kRcx = 1;

// How far before the kind store the ray's stores may start, and how far before
// those the start's copy may.
constexpr std::size_t kRayWindow = 18;
constexpr std::size_t kStartWindow = 0x14;
// How far after the getter's vtable load its call may be.
constexpr std::size_t kCallWindow = 12;

// One move with a [base] or [base + disp8] operand and no SIB:
// [F3] [REX] [0F] op modrm [disp8] [imm], for the opcodes named above.
struct Move {
    std::size_t End = 0;
    unsigned Op = 0;
    bool Wide = false;
    unsigned Reg = 0;
    unsigned Base = 0;
    std::uint32_t Disp = 0;
    std::uint32_t Imm = 0;
};

std::optional<Move> DecodeMove(const unsigned char* code, std::size_t available, std::size_t at) {
    std::size_t p = at;
    const bool f3 = p < available && code[p] == 0xF3;
    if (f3) ++p;
    unsigned rex = 0;
    if (p < available && (code[p] & 0xF0) == 0x40) rex = code[p++];
    const bool escaped = p < available && code[p] == 0x0F;
    if (escaped) ++p;
    if (p + 2 > available) return std::nullopt;
    Move move;
    move.Op = escaped ? 0x0F00u | code[p] : code[p];
    const unsigned char modrm = code[p + 1];
    p += 2;
    const bool known = escaped ? (move.Op == kMovlps && !f3) || (move.Op == kMovss && f3)
                               : !f3 && (move.Op == kMovLoad || move.Op == kMovStore || move.Op == kMovImm32 ||
                                         move.Op == kMovImm8);
    const unsigned mod = modrm >> 6;
    const unsigned rm = modrm & 7u;
    if (!known || rm == 4 || mod > 1 || (mod == 0 && rm == 5)) return std::nullopt;
    move.Wide = (rex & 8u) != 0;
    move.Reg = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
    move.Base = rm | ((rex & 1u) << 3);
    if (mod == 1) {
        if (p >= available || code[p] >= 0x80) return std::nullopt;
        move.Disp = code[p++];
    }
    if (move.Op == kMovImm32 || move.Op == kMovImm8) {
        const std::size_t size = move.Op == kMovImm32 ? 4 : 1;
        if (((modrm >> 3) & 7u) != 0 || p + size > available) return std::nullopt;
        move.Imm = size == 4 ? Read32(code + p) : code[p];
        p += size;
    }
    move.End = p;
    return move;
}

std::optional<Move> MoveAt(const unsigned char* code, std::size_t available, std::size_t at, unsigned op,
                           bool wide) {
    auto move = DecodeMove(code, available, at);
    if (!move || move->Op != op || move->Wide != wide) return std::nullopt;
    return move;
}

// The offset of the 12 bytes of float stores to [out + ...] that run from
// `from` to exactly `to`, each store following on from the last, or nothing.
std::optional<std::uint32_t> FloatRun(const unsigned char* code, std::size_t available, std::size_t from,
                                      std::size_t to, unsigned out) {
    std::size_t p = from;
    std::uint32_t first = 0, next = 0, covered = 0;
    while (p < to) {
        const auto store = DecodeMove(code, available, p);
        if (!store || store->Base != out || (store->Op != kMovlps && store->Op != kMovss)) return std::nullopt;
        if (covered == 0) {
            first = store->Disp;
        } else if (store->Disp != next) {
            return std::nullopt;
        }
        const std::uint32_t size = store->Op == kMovlps ? 8 : 4;
        next = store->Disp + size;
        covered += size;
        p = store->End;
    }
    if (p != to || covered != 12) return std::nullopt;
    return first;
}

// The offset a 12-byte copy from [source] (mov r32, [source + 8] /
// mov [out + X + 8], r32 / mov r64, [source] / mov [out + X], r64) starting at
// `at` writes, with `end` just past it, and the source in `source`.
std::optional<std::uint32_t> CopyFrom(const unsigned char* code, std::size_t available, std::size_t at,
                                      unsigned out, unsigned& source, std::size_t& end) {
    const auto high = MoveAt(code, available, at, kMovLoad, false);
    if (!high || high->Disp != 8 || high->Base == out) return std::nullopt;
    const auto highStore = MoveAt(code, available, high->End, kMovStore, false);
    if (!highStore || highStore->Base != out || highStore->Reg != high->Reg) return std::nullopt;
    const auto low = MoveAt(code, available, highStore->End, kMovLoad, true);
    if (!low || low->Base != high->Base || low->Disp != 0) return std::nullopt;
    const auto lowStore = MoveAt(code, available, low->End, kMovStore, true);
    if (!lowStore || lowStore->Base != out || lowStore->Reg != low->Reg || lowStore->Disp + 8 != highStore->Disp) {
        return std::nullopt;
    }
    source = high->Base;
    end = lowStore->End;
    return lowStore->Disp;
}

}  // namespace

std::size_t HitLayout::Bytes() const {
    return std::max({Start + 12, Ray + 12, Kind + 4, Block + 12, Position + 12});
}

std::optional<HitLayout> DecodeMissedHit(const unsigned char* code, std::size_t available, std::size_t at) {
    const auto kind = MoveAt(code, available, at, kMovImm32, false);
    if (!kind) return std::nullopt;
    const unsigned out = kind->Base;
    const auto face = MoveAt(code, available, kind->End, kMovImm8, false);
    if (!face || face->Base != out || face->Disp != kind->Disp + 4 || face->Imm != 0) return std::nullopt;
    const auto block = MoveAt(code, available, face->End, kMovImm32, true);
    if (!block || block->Base != out || block->Imm != 0) return std::nullopt;
    const auto blockHigh = MoveAt(code, available, block->End, kMovImm32, false);
    if (!blockHigh || blockHigh->Base != out || blockHigh->Disp != block->Disp + 8 || blockHigh->Imm != 0) {
        return std::nullopt;
    }
    // The end is copied low half first, the start high half first.
    const auto endLow = MoveAt(code, available, blockHigh->End, kMovLoad, true);
    if (!endLow || endLow->Disp != 0 || endLow->Base == out) return std::nullopt;
    const auto position = MoveAt(code, available, endLow->End, kMovStore, true);
    if (!position || position->Base != out || position->Reg != endLow->Reg) return std::nullopt;
    const auto endHigh = MoveAt(code, available, position->End, kMovLoad, false);
    if (!endHigh || endHigh->Base != endLow->Base || endHigh->Disp != 8) return std::nullopt;
    const auto positionHigh = MoveAt(code, available, endHigh->End, kMovStore, false);
    if (!positionHigh || positionHigh->Base != out || positionHigh->Reg != endHigh->Reg ||
        positionHigh->Disp != position->Disp + 8) {
        return std::nullopt;
    }

    // The ray's stores run up to the kind store. Every reading of them must
    // put the ray in one place, and the earliest is where they begin.
    std::optional<std::uint32_t> ray;
    std::size_t rayAt = 0;
    for (std::size_t from = at > kRayWindow ? at - kRayWindow : 0; from < at; ++from) {
        const auto read = FloatRun(code, available, from, at, out);
        if (!read) continue;
        if (ray && *ray != *read) return std::nullopt;
        if (!ray) rayAt = from;
        ray = read;
    }
    if (!ray) return std::nullopt;

    // The start's copy ends at the ray's stores, or one subps xmm, xmm before
    // them, and reads another pointer than the end's.
    std::optional<std::uint32_t> start;
    for (std::size_t from = rayAt > kStartWindow ? rayAt - kStartWindow : 0; from < rayAt; ++from) {
        unsigned source = 0;
        std::size_t end = 0;
        const auto read = CopyFrom(code, available, from, out, source, end);
        if (!read || source == endLow->Base) continue;
        const bool subps = end + 3 == rayAt && code[end] == 0x0F && code[end + 1] == 0x5C && code[end + 2] >= 0xC0;
        if (end != rayAt && !subps) continue;
        if (start && *start != *read) return std::nullopt;
        start = read;
    }
    if (!start) return std::nullopt;

    HitLayout layout;
    layout.Start = *start;
    layout.Ray = *ray;
    layout.Kind = kind->Disp;
    layout.Block = block->Disp;
    layout.Position = position->Disp;
    layout.Nothing = static_cast<std::int32_t>(kind->Imm);
    return layout;
}

std::optional<HitUse> DecodeHitUse(const unsigned char* code, std::size_t available, std::size_t at) {
    // mov rax, [rax + slot], disp32 or disp8.
    if (at + 4 > available || code[at] != 0x48 || code[at + 1] != 0x8B) return std::nullopt;
    HitUse use;
    std::size_t p;
    if (code[at + 2] == 0x80 && at + 7 <= available) {
        use.Slot = Read32(code + at + 3);
        p = at + 7;
    } else if (code[at + 2] == 0x40 && code[at + 3] < 0x80) {
        use.Slot = code[at + 3];
        p = at + 4;
    } else {
        return std::nullopt;
    }
    std::size_t call = p;
    while (call < p + kCallWindow && call + 6 <= available && !(code[call] == 0xFF && code[call + 1] == 0x15)) {
        ++call;
    }
    if (call >= p + kCallWindow || call + 6 > available) return std::nullopt;
    std::size_t q = call + 6;
    if (q < available && code[q] == 0x90) ++q;

    const auto store = MoveAt(code, available, q, kMovImm32, false);
    if (store && store->Base == kRax) {
        use.Use = HitUse::What::Kind;
        use.Field = store->Disp;
        use.Value = store->Imm;
        return use;
    }

    // The field's address handed in rdx to a virtual call on the object, made
    // through the call guard, and a 64-bit read off what the call returns.
    if (q + 4 > available || code[q] != 0x48 || code[q + 1] != 0x8D || code[q + 2] != 0x50 || code[q + 3] >= 0x80) {
        return std::nullopt;
    }
    use.Use = HitUse::What::Block;
    use.Field = code[q + 3];
    q += 4;
    const auto vtable = MoveAt(code, available, q, kMovLoad, true);
    if (!vtable || vtable->Reg != kRax || vtable->Disp != 0 || vtable->Base == kRax) return std::nullopt;
    const auto method = MoveAt(code, available, vtable->End, kMovLoad, true);
    if (!method || method->Reg != kRax || method->Base != kRax) return std::nullopt;
    q = method->End;
    if (q + 3 > available || (code[q] & 0xF0) != 0x40 || (code[q] & 8u) == 0 || (code[q + 2] & 0xC0) != 0xC0) {
        return std::nullopt;
    }
    const unsigned rex = code[q];
    const unsigned reg = ((code[q + 2] >> 3) & 7u) | ((rex & 4u) << 1);
    const unsigned rm = (code[q + 2] & 7u) | ((rex & 1u) << 3);
    const bool intoRcx = (code[q + 1] == 0x89 && rm == kRcx && reg == vtable->Base) ||
                         (code[q + 1] == 0x8B && reg == kRcx && rm == vtable->Base);
    q += 3;
    if (!intoRcx || q + 6 > available || code[q] != 0xFF || code[q + 1] != 0x15) return std::nullopt;
    q += 6;
    if (q < available && code[q] == 0x90) ++q;
    const auto read = MoveAt(code, available, q, kMovLoad, true);
    if (!read || read->Base != kRax || read->Disp == 0) return std::nullopt;
    use.Value = read->Disp;
    return use;
}

HitEvidence ResolveHitEvidence(const ModuleImage& image) {
    const unsigned char* const text = image.Base + image.TextRva;
    const std::size_t size = image.TextSize;
    HitEvidence evidence;
    std::size_t misses = 0;
    bool disagree = false;
    for (std::size_t i = 0; i + 1 < size; ++i) {
        const unsigned char b = text[i];
        if (b == 0xC7 || (b == 0x41 && text[i + 1] == 0xC7)) {
            const auto layout = DecodeMissedHit(text, size, i);
            if (layout) {
                ++misses;
                if (evidence.Layout && !(*evidence.Layout == *layout) && !disagree) {
                    disagree = true;
                    log::Line("  the inlined HitResult miss at RVA 0x%X is laid out differently from the ones "
                              "before it; not guessing.",
                              image.TextRva + static_cast<std::uint32_t>(i));
                }
                evidence.Layout = layout;
            }
        } else if (b == 0x48 && text[i + 1] == 0x8B) {
            const auto use = DecodeHitUse(text, size, i);
            if (use) evidence.Uses.push_back(*use);
        }
    }
    if (disagree) {
        evidence.Layout.reset();
    } else if (!evidence.Layout) {
        log::Line("  no inlined HitResult(start, end) for a missed pick reads as one.");
    } else {
        const HitLayout& l = *evidence.Layout;
        log::Line("  HitResult by %zu inlined misses: start +0x%X, ray +0x%X, kind +0x%X (%d is a miss), "
                  "block +0x%X, hit position +0x%X.",
                  misses, l.Start, l.Ray, l.Kind, l.Nothing, l.Block, l.Position);
    }
    return evidence;
}

bool ConfirmHitLayout(const HitEvidence& evidence, std::uint32_t slot, HitLayout& out) {
    if (!evidence.Layout) return false;
    const HitLayout& layout = *evidence.Layout;
    std::size_t kinds = 0, blocks = 0;
    for (const HitUse& use : evidence.Uses) {
        if (use.Slot != slot) continue;
        if (use.Use == HitUse::What::Kind) {
            if (use.Field != layout.Kind || static_cast<std::int32_t>(use.Value) != layout.Nothing) {
                log::Line("  a caller of the hit result getter stores %d at +0x%X, not a miss at the kind; "
                          "not guessing.",
                          static_cast<std::int32_t>(use.Value), use.Field);
                return false;
            }
            ++kinds;
        } else {
            if (use.Field != layout.Block) {
                log::Line("  a caller of the hit result getter looks a block up at +0x%X, not +0x%X; not guessing.",
                          use.Field, layout.Block);
                return false;
            }
            ++blocks;
        }
    }
    if (kinds == 0 || blocks == 0) {
        log::Line("  the hit result getter's callers do not both clear its kind (%zu) and look its block up (%zu).",
                  kinds, blocks);
        return false;
    }
    out = layout;
    return true;
}

}  // namespace uht::bedrock::discovery
