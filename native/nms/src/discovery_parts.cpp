// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_parts.h"

#include <algorithm>
#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace uht::nms::discover {

using cameraunlock::memory::DecodeX64;

namespace {

// How many chained unwind entries Chunks follows back to a function's first chunk.
constexpr int kMaxChainHops = 8;
// How many vtable slots SlotCount reads at most.
constexpr int kMaxSlots = 256;

// Up to `max` instructions from `rva` that start before `end`.
std::vector<Insn> DecodeBefore(const Image& img, std::uint32_t rva, int max, std::uint32_t end) {
    std::vector<Insn> out;
    for (int i = 0; i < max && rva < end && img.Text().Contains(rva); ++i) {
        Insn in;
        const std::size_t avail = img.Text().rva + img.Text().size - rva;
        if (!DecodeX64(img.At(rva), avail, rva, in)) break;
        out.push_back(in);
        rva += in.len;
    }
    return out;
}

}  // namespace

std::string Format(const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return buf;
}

std::uint64_t U64(const Image& img, std::uint32_t rva) {
    std::uint64_t v = 0;
    std::memcpy(&v, img.At(rva), 8);
    return v;
}

std::int32_t I32(const Image& img, std::uint32_t rva) {
    std::int32_t v = 0;
    std::memcpy(&v, img.At(rva), 4);
    return v;
}

std::uint32_t RipTargetAt(const Image& img, std::uint32_t at, std::uint32_t dispAt, std::uint32_t len) {
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(at) + len + I32(img, at + dispAt));
}

std::uint32_t Slot(const Image& img, std::uint32_t vtable, int i) {
    const std::uint64_t at = U64(img, vtable + 8u * static_cast<std::uint32_t>(i));
    if (at < img.PointerBase()) return 0;
    const std::uint64_t rva = at - img.PointerBase();
    return img.Text().Contains(rva) ? static_cast<std::uint32_t>(rva) : 0;
}

int SlotCount(const Image& img, std::uint32_t vtable) {
    int n = 0;
    while (n < kMaxSlots && img.Rdata().Contains(vtable + 8u * n, 8) && Slot(img, vtable, n)) ++n;
    return n;
}

bool Vtable(const Image& img, const std::string& cls, std::uint32_t& out, std::string& why) {
    Fail fail(why);
    return cameraunlock::memory::x64::FindVtable(img, cameraunlock::memory::x64::MangledClass(cls), out, fail);
}

std::vector<Insn> Decode(const Image& img, std::uint32_t rva, int max) { return DecodeBefore(img, rva, max, UINT32_MAX); }

bool IsCmpByteMem(const Insn& in, int base) { return in.opcode == 0x80 && in.reg == 7 && in.IsMem(base) && in.has_imm; }

bool IsCallThrough(const Insn& in, int base) { return in.opcode == 0xFF && in.reg == 2 && in.IsMem(base); }

bool RipLoad(const Insn& in, int dst, std::uint32_t& target) {
    if (!insn::IsMovRegFromMem(in, dst) || !in.IsRipRelative()) return false;
    target = in.RipTarget();
    return true;
}

bool AddImm(const Insn& in, int reg, std::uint32_t& imm) {
    if (in.opcode != 0x81 || !in.rex_w || in.mod != 3 || in.rm != reg || (in.reg & 7) != 0 || !in.has_imm) return false;
    imm = static_cast<std::uint32_t>(in.imm);
    return true;
}

std::vector<Chunk> Chunks(const Image& img) {
    const Section& pd = img.Exceptions();
    std::vector<Chunk> out;
    out.reserve(pd.size / 12);
    for (std::uint32_t at = pd.rva; at + 12 <= pd.rva + pd.size; at += 12) {
        const std::uint32_t begin = img.U32(at), end = img.U32(at + 4);
        std::uint32_t unwind = img.U32(at + 8), primary = begin;
        // UNW_FLAG_CHAININFO leads back to the function's first chunk.
        for (int hop = 0; hop < kMaxChainHops && img.Has(unwind, 4); ++hop) {
            const std::uint8_t flags = img.U8(unwind) >> 3;
            if ((flags & 0x4) == 0) break;
            const std::uint8_t codes = img.U8(unwind + 2);
            const std::uint32_t chained = unwind + 4 + ((codes + 1u) & ~1u) * 2u;
            if (!img.Has(chained, 12)) break;
            primary = img.U32(chained);
            unwind = img.U32(chained + 8);
        }
        out.push_back({begin, end, primary});
    }
    return out;
}

std::uint32_t PrimaryAt(const std::vector<Chunk>& chunks, std::uint32_t rva) {
    std::size_t lo = 0, hi = chunks.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (rva < chunks[mid].begin) hi = mid;
        else if (rva >= chunks[mid].end) lo = mid + 1;
        else return chunks[mid].primary;
    }
    return 0;
}

std::vector<Insn> DecodeChunk(const Image& img, const Chunk& c) { return DecodeBefore(img, c.begin, INT_MAX, c.end); }

std::vector<Insn> FunctionCode(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t primary) {
    std::vector<Insn> out;
    for (const Chunk& c : chunks)
        if (c.primary == primary)
            for (const Insn& in : DecodeChunk(img, c)) out.push_back(in);
    return out;
}

std::vector<std::uint32_t> Strings(const Image& img, const char* text) {
    // Looked for from its first character, not the NUL before it, which the
    // data is full of.
    const std::string needle = text + std::string(1, '\0');
    std::vector<std::uint32_t> out;
    for (const std::uint32_t at : img.Find(img.Rdata(), needle.data(), needle.size()))
        if (at > img.Rdata().rva && *img.At(at - 1) == 0) out.push_back(at);
    return out;
}

Around GapCode(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t rva) {
    const Section& text = img.Text();
    const auto c = std::upper_bound(chunks.begin(), chunks.end(), rva, [](std::uint32_t at, const Chunk& k) { return at < k.begin; });
    const std::uint32_t textEnd = text.rva + text.size;
    const std::uint32_t from = c == chunks.begin() ? text.rva : std::max(std::prev(c)->end, text.rva);
    const std::uint32_t to = c == chunks.end() ? textEnd : std::min(c->begin, textEnd);
    Around out{from, {}};
    for (std::uint32_t at = from; at < to;) {
        // int3 pads one leaf function from the next.
        if (img.U8(at) == 0xCC) {
            ++at;
            continue;
        }
        Insn in;
        if (!DecodeX64(img.At(at), to - at, at, in)) break;
        out.code.push_back(in);
        at += in.len;
    }
    return out;
}

Around CodeAround(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t rva) {
    if (const std::uint32_t f = PrimaryAt(chunks, rva)) return {f, FunctionCode(img, chunks, f)};
    return GapCode(img, chunks, rva);
}

Refs RefsTo(const Image& img, const std::vector<Chunk>& chunks, const std::vector<std::uint32_t>& targets) {
    Refs out;
    if (targets.empty()) return out;
    const auto [lo, hi] = std::minmax_element(targets.begin(), targets.end());
    const std::int64_t first = static_cast<std::int64_t>(*lo) - 4;
    const std::uint64_t span = *hi - first;
    const Section& text = img.Text();
    const std::uint8_t* bytes = img.At(0);
    std::map<std::uint32_t, std::vector<Insn>> decoded;  // chunk or gap start -> its code
    for (std::uint32_t i = text.rva; i + 4 <= text.rva + text.size; ++i) {
        // The displacement ends the instruction, or comes before an immediate of 1, 2 or 4 bytes.
        std::int32_t disp;
        std::memcpy(&disp, bytes + i, 4);
        const std::int64_t end = static_cast<std::int64_t>(i) + 4 + disp;
        if (static_cast<std::uint64_t>(end - first) > span) continue;
        bool named = false;
        for (const int tail : {0, 1, 2, 4})
            named = named || std::find(targets.begin(), targets.end(), static_cast<std::uint32_t>(end + tail)) != targets.end();
        if (!named) continue;
        const auto c = std::upper_bound(chunks.begin(), chunks.end(), i, [](std::uint32_t rva, const Chunk& k) { return rva < k.begin; });
        const bool inChunk = c != chunks.begin() && i < std::prev(c)->end;
        const std::uint32_t start = inChunk ? std::prev(c)->begin : (c == chunks.begin() ? text.rva : std::prev(c)->end);
        if (!decoded.count(start)) decoded[start] = inChunk ? DecodeChunk(img, *std::prev(c)) : GapCode(img, chunks, i).code;
        const std::vector<Insn>& code = decoded[start];
        const auto in = std::find_if(code.begin(), code.end(), [&](const Insn& x) { return x.rva + x.len >= i + 4; });
        if (in == code.end()) {
            ++out.unread;
            continue;
        }
        if (in->rva < i && in->IsRipRelative() && std::find(targets.begin(), targets.end(), in->RipTarget()) != targets.end()) {
            std::vector<Insn>& found = out.by[in->RipTarget()];
            if (found.empty() || found.back().rva != in->rva) found.push_back(*in);
        } else if (!inChunk) {
            // A gap decoded from its start can fall out of step on data in it;
            // the candidate may then be a reference the decode went past.
            ++out.unread;
        }
    }
    return out;
}

}  // namespace uht::nms::discover
