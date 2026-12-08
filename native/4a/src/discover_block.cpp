// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Metro Exodus: the view builder, its camera block and projection, the
// transform row writer and the attached items' placement.

#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "discovery.h"

namespace uht::four_a {
namespace {

namespace insn = cameraunlock::memory::x64::insn;
using namespace shape;

// Where the builder extracts the frustum planes into.
constexpr std::int64_t kFrustum = 0x200;
// How far up the callers a static block is looked for, through functions
// that hand their own first argument on (the projection writer between the
// publishers and the builder).
constexpr int kCallerDepth = 3;

// lea rcx, [reg + disp] with no index: the register and displacement, else nothing.
bool LeaRcxField(const Insn& in, int& base, std::int64_t& disp) {
    if (!insn::IsLea(in, insn::kRcx) || in.index != Insn::kNone || in.base == Insn::kNone || in.base == Insn::kRip) return false;
    base = in.base;
    disp = in.disp;
    return true;
}

struct Call {
    int base = Insn::kNone;  // rcx as base + disp, when a lea set it
    std::int64_t disp = 0;
    std::uint32_t target = 0;  // 0 for an indirect call
};

// Every call in `fn`, with what rcx held when it was made.
std::vector<Call> CallsWithRcx(const Insns& fn) {
    std::vector<Call> calls;
    int base = Insn::kNone;
    std::int64_t disp = 0;
    for (const Insn& in : fn) {
        const bool direct = in.relative && in.len == 5 && in.opcode == 0xE8;
        const bool indirect = IsIndirectCall(in);
        if (direct || indirect) {
            calls.push_back({base, disp, direct ? in.target : 0});
            base = Insn::kNone;
            continue;
        }
        int b = Insn::kNone;
        std::int64_t d = 0;
        if (LeaRcxField(in, b, d)) {
            base = b;
            disp = d;
        } else if (insn::Clobbers(in, insn::kRcx)) {
            base = Insn::kNone;
        }
    }
    return calls;
}

bool IsBuilder(const Insns& fn, std::uint32_t& narrow) {
    const std::vector<Call> calls = CallsWithRcx(fn);
    for (std::size_t k = 0; k + 2 < calls.size(); ++k) {
        const Call &a = calls[k], &b = calls[k + 1], &c = calls[k + 2];
        if (a.base == Insn::kNone || a.base != b.base || a.base != c.base) continue;
        if (a.disp != kBlockView || b.disp != kBlockViewProjection || c.disp != kFrustum) continue;
        if (a.target == 0 || a.target != b.target || c.target == 0) continue;
        narrow = a.target;
        return true;
    }
    return false;
}

// movss xmm, [base + disp]: F3 (REX) 0F 10.
bool IsMovssLoad(const Image& img, const Insn& in, int base) {
    return in.opcode == 0x0F && in.opcode2 == 0x10 && !in.vex && in.IsMem(base) && img.U8(in.rva) == 0xF3;
}

// The functions with a lea rcx, [reg + 0x200] in them: the only ones worth decoding.
std::set<std::uint32_t> FrustumCandidates(const Image& img, const Analysis& an) {
    std::set<std::uint32_t> out;
    const cameraunlock::memory::pe::Section& t = img.Text();
    for (std::uint32_t at = t.rva; at + 7 <= t.rva + t.size; ++at) {
        const std::uint8_t rex = img.U8(at);
        if ((rex & 0xFA) != 0x48 || img.U8(at + 1) != 0x8D) continue;  // REX.W, optionally REX.B
        const std::uint8_t modrm = img.U8(at + 2);
        if ((modrm & 0xF8) != 0x88 || (modrm & 7) == 4) continue;  // mod 10, reg rcx, no SIB
        if (img.U32(at + 3) != static_cast<std::uint32_t>(kFrustum)) continue;
        if (const std::uint32_t fn = an.PrimaryOf(at)) out.insert(fn);
    }
    return out;
}

}  // namespace

// The register the builder copies its block into before its first call (mov
// reg, rcx while rcx still holds its first argument, in a register the call
// keeps), then the sixteen floats it loads through that register,
// left as it was, between that call and the next: one 4x4 matrix, row after
// row, whose m11 is 0x14 past the first. What the builder writes into the
// block (`written`) is not that matrix.
bool DiscoverProjectionM11(const Image& img, const Analysis& an, std::uint32_t viewBuilder, std::uint32_t& m11, Fail& fail) {
    const Insns& fn = an.Function(viewBuilder);
    const auto vex = [&](const Insn& in) {
        return fail("the view builder runs a VEX instruction at %s, and VEX code is not followed", Hex(in.rva).c_str());
    };
    int block = Insn::kNone;
    bool rcxIsBlock = true;
    std::size_t k = 0;
    for (; k < fn.size() && !LeavesLine(fn[k]); ++k) {
        if (fn[k].vex) return vex(fn[k]);
        const std::uint8_t* code = img.At(fn[k].rva);
        if (block != Insn::kNone && MayWrite(code, fn[k], block)) block = Insn::kNone;
        const int dst = insn::RegRegDst(fn[k]);
        if (rcxIsBlock && dst != Insn::kNone && dst != insn::kRcx && insn::IsMovRegReg(fn[k], dst, insn::kRcx)) block = dst;
        if (MayWrite(code, fn[k], insn::kRcx)) rcxIsBlock = false;
    }
    if (k == fn.size() || !insn::IsCall(fn[k])) return fail("the view builder leaves straight-line code before its first direct call");
    if (block == Insn::kNone || MayWrite(img.At(fn[k].rva), fn[k], block)) return fail("the view builder keeps its block in no register across its first call");
    std::set<std::int64_t> loads;
    for (++k; k < fn.size() && !LeavesLine(fn[k]); ++k) {
        if (fn[k].vex) return vex(fn[k]);
        if (MayWrite(img.At(fn[k].rva), fn[k], block)) return fail("the view builder changes the register its block is in before its second call");
        if (IsMovssLoad(img, fn[k], block)) loads.insert(fn[k].disp);
    }
    const std::int64_t first = loads.empty() ? 0 : *loads.begin();
    bool rows = loads.size() == 16 && first >= 0 && *loads.rbegin() - first == 0x3C;
    for (const std::int64_t d : loads) rows = rows && (d - first) % 4 == 0;
    if (!rows) return fail("the view builder loads %zu floats off its block after its first call, not one 4x4 matrix", loads.size());
    // The float view and view-projection it narrows, the doubles it builds
    // them in (sixteen each, at +0x100 and +0x180), and the frustum: up to
    // sixteen 0x20-byte planes, then their count, a word. The same in both
    // Steam builds.
    const std::pair<std::int64_t, std::int64_t> written[] = {{kBlockView, 0x40}, {kBlockViewProjection, 0x40}, {0x100, 0x100}, {kFrustum, 0x202}};
    for (const auto& [at, size] : written)
        if (first < at + size && at < first + 0x40)
            return fail("the matrix the view builder loads at +%s overlaps what it writes into the block", Hex(static_cast<std::uint32_t>(first)).c_str());
    m11 = static_cast<std::uint32_t>(first + kM11FromM00);
    return true;
}

bool DiscoverPipeline(const Image& img, const Analysis& an, Pipeline& out, Fail& fail) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> builders;  // function, narrow
    for (std::uint32_t fn : FrustumCandidates(img, an)) {
        std::uint32_t narrow = 0;
        if (IsBuilder(an.Function(fn), narrow)) builders.emplace_back(fn, narrow);
    }
    if (builders.empty()) {
        std::string why;
        Fail renderFail(why);
        if (DiscoverRenderCamera(img, an, out, renderFail)) return true;
        return fail("no function narrows a block's +0x40 and +0xC0 through one routine and then fills its +0x200 frustum, "
                    "and no render camera builds a static block's: %s",
                    why.c_str());
    }
    if (builders.size() > 1) {
        std::vector<std::uint32_t> fns;
        for (const auto& [fn, narrow] : builders) fns.push_back(fn);
        return fail("%zu functions have the view builder's shape:%s", builders.size(), HexList(fns).c_str());
    }
    out.viewBuilder = builders[0].first;
    out.narrow = builders[0].second;

    std::set<std::uint32_t> statics, seen{out.viewBuilder};
    std::vector<std::uint32_t> frontier{out.viewBuilder};
    for (int depth = 0; depth < kCallerDepth && !frontier.empty(); ++depth) {
        std::vector<std::uint32_t> next;
        for (std::uint32_t target : frontier) {
            for (const auto& ref : an.RelTo(target)) {
                std::uint32_t at = 0;
                switch (RcxAtSite(an, ref.site, at)) {
                    case RcxAt::Static:
                        if (img.Data().Contains(at)) statics.insert(at);
                        break;
                    case RcxAt::Own: {
                        const std::uint32_t caller = an.PrimaryOf(ref.site);
                        if (caller && seen.insert(caller).second) next.push_back(caller);
                        break;
                    }
                    case RcxAt::Other:
                        break;
                }
            }
        }
        frontier = std::move(next);
    }
    if (statics.empty()) return fail("the view builder at %s is never handed a static camera block", Hex(out.viewBuilder).c_str());
    if (statics.size() > 1) {
        return fail("the view builder is handed %zu statics, not one camera block:%s", statics.size(), HexList(statics).c_str());
    }
    out.cameraBlock = *statics.begin();
    return true;
}

namespace {

// The 2020 build's reader follows the same chain inline, with a constant
// standing for the parent field of an entity that is not there:
//   mov rax, [rdi + owner] ; mov edx, parent ; mov rcx, [rax] ; test rcx, rcx ;
//   lea rax, [rcx + parent - adjust] ; cmove rax, rdx ; mov rax, [rax] ;
//   mov rdx, [rax] ; test rdx, rdx ; lea rcx, [rdx - adjust]
bool InlineHudChain(const Insns& code, std::int64_t& owner, std::int64_t& parent, std::int64_t& adjust) {
    const auto load = [](const Insn& x, int from) { return x.opcode == 0x8B && x.rex_w && x.IsMem(from) && x.disp == 0; };
    const auto lea = [](const Insn& x, int from) { return x.opcode == 0x8D && x.rex_w && x.IsMem(from); };
    for (std::size_t j = 0; j < code.size(); ++j) {
        const Insn& a = code[j];
        if (a.opcode != 0x8B || !a.rex_w || !a.HasMemory() || a.base == Insn::kRip || a.index != Insn::kNone || a.disp <= 0) continue;
        // Between the owner's load and the field's lea only one constant, the
        // reference's load and a test may come, and neither load is overwritten.
        std::int64_t absent = 0;
        int ref = -1, constant = -1;
        std::size_t l = j + 1;
        bool line = true;
        for (; line && l < code.size() && l < j + 6; ++l) {
            const Insn& x = code[l];
            if (x.opcode >= 0xB8 && x.opcode <= 0xBF && x.has_imm && !x.rex_w) {
                constant = (x.opcode - 0xB8) | (x.rex_b ? 8 : 0);
                line = absent == 0 && constant != a.reg && constant != ref;
                absent = x.imm;
            } else if (ref < 0 && load(x, a.reg)) {
                ref = x.reg;
                line = ref != constant;
            } else if (ref >= 0 && lea(x, ref)) {
                break;
            } else {
                line = x.opcode == 0x85;
            }
        }
        if (!line || l >= code.size() || l >= j + 6 || code[l].disp <= 0 || absent <= code[l].disp) continue;
        // The constant stands in for the field's address when the reference is null.
        std::size_t c = l + 1;
        if (c < code.size() && !load(code[c], code[l].reg)) {
            const Insn& x = code[c];
            if (x.opcode != 0x0F || x.opcode2 < 0x40 || x.opcode2 > 0x4F || x.mod != 3 || x.reg != code[l].reg || x.rm != constant) continue;
            ++c;
        }
        if (c + 1 >= code.size() || !load(code[c], code[l].reg) || !load(code[c + 1], code[c].reg)) continue;
        const std::int64_t back = absent - code[l].disp;
        const int parentRef = code[c + 1].reg;
        bool backed = false;
        for (std::size_t n = c + 2; n < code.size() && n < c + 5 && !backed; ++n) {
            backed = lea(code[n], parentRef) && code[n].disp == -back;
            if (!backed && insn::Clobbers(code[n], parentRef)) break;
        }
        if (!backed) continue;
        owner = a.disp;
        parent = absent;
        adjust = back;
        return true;
    }
    return false;
}

}  // namespace

bool FindHudSync(const Image& img, const Analysis& an, HudSync& out, Fail& fail) {
    const char* name = "hud_sync_with_camera";
    std::uint32_t text = 0;
    if (!StringOnce(img, name, text, fail)) return false;
    const std::uint64_t pointer = img.PointerBase() + text;
    const std::vector<std::uint32_t> records = img.Find(img.Data(), &pointer, sizeof(pointer), 8);
    if (records.size() != 1) return fail("\"%s\" is named by %zu pointers in .data, not one", name, records.size());
    // A console variable's record is its vtable, its name's pointer and its
    // own fields up to the next record's vtable, and one of those fields points
    // at the value, which the record keeps inside itself (both Steam builds of
    // Exodus: name +0, the pointer +0x10, the value +0x20, the next record +0x28).
    const std::uint32_t record = records[0];
    const auto slotAt = [&](std::uint32_t at) {
        std::uint64_t v = 0;
        std::memcpy(&v, img.At(at), sizeof(v));
        return v;
    };
    if (record < 8 || !img.Data().Contains(record - 8, 8)) return fail("the record of \"%s\" starts .data", name);
    const std::uint64_t vtable = slotAt(record - 8);
    if (vtable < img.PointerBase() || !img.Rdata().Contains(vtable - img.PointerBase(), 8))
        return fail("the record of \"%s\" has no vtable in .rdata before its name", name);
    // The furthest a record of its kind could run, well past the 0x28 bytes of both Steam builds' records.
    constexpr std::uint32_t kRecordSpan = 0x100;
    std::uint32_t end = record + 8;
    while (end < record + kRecordSpan && img.Data().Contains(end, 8) && slotAt(end) != vtable) end += 8;
    if (end >= record + kRecordSpan || !img.Data().Contains(end, 8))
        return fail("the record of \"%s\" is followed by no record of its kind", name);
    std::vector<std::uint32_t> values;
    for (std::uint32_t at = record + 8; at < end; at += 8) {
        const std::uint64_t v = slotAt(at);
        if (v > img.PointerBase() + at && v < img.PointerBase() + end) values.push_back(static_cast<std::uint32_t>(v - img.PointerBase()));
    }
    if (values.size() != 1) return fail("the record of \"%s\" points into itself %zu times, not once", name, values.size());
    const std::uint32_t value = values[0];
    const std::set<std::uint32_t> readers = FunctionsReading(an, value);
    if (readers.size() != 1) return fail("%zu functions read \"%s\", not one", readers.size(), name);
    const std::uint32_t place = *readers.begin();
    const char* where = "the hud_sync_with_camera reader";

    const Insns& code = an.Function(place);
    std::int64_t owner = 0, adjust = 0;
    std::size_t i = 0;
    for (; i < code.size() && !owner; ++i) {
        if (!insn::IsCall(code[i]) || !code[i].relative) continue;
        const Insns leaf = an.Leaf(code[i].target, 8);
        Walk walk(leaf);
        const Insn* in = walk.Next([](const Insn& x) { return insn::IsMovRegFromMem(x, insn::kRax) && x.IsMem(insn::kRcx) && x.disp > 0; });
        if (!in) continue;
        const std::int64_t field = in->disp;
        if (!walk.Next([](const Insn& x) { return insn::IsMovRegFromMem(x, insn::kRcx) && x.IsMem(insn::kRax) && x.disp == 0; })) continue;
        in = walk.Next([](const Insn& x) { return insn::IsLea(x, insn::kRax) && x.IsMem(insn::kRcx) && x.disp < 0; });
        if (!in || !walk.Next([](const Insn& x) { return insn::IsRet(x); })) continue;
        owner = field;
        adjust = -in->disp;
    }
    std::int64_t parent = 0;
    if (owner) {
        // The entity comes back in rax: its parent field is the first load
        // into rcx while rax still holds it, followed to the parent's reference.
        std::size_t k = i;
        while (k < code.size() && !insn::IsMovRegFromMem(code[k], insn::kRcx)) {
            if (LeavesLine(code[k]) || insn::Clobbers(code[k], insn::kRax)) return fail("%s reads no field of the entity it asked for", where);
            ++k;
        }
        if (k + 3 > code.size() || !code[k].IsMem(insn::kRax) || code[k].disp <= 0)
            return fail("%s reads no field of the entity it asked for", where);
        parent = code[k].disp;
        if (!insn::IsMovRegFromMem(code[k + 1], insn::kRax) || !code[k + 1].IsMem(insn::kRcx) || code[k + 1].disp != 0)
            return fail("%s does not follow the entity's field at +%s", where, Hex(static_cast<std::uint32_t>(parent)).c_str());
        std::size_t m = k + 2;
        while (m < code.size() && !insn::IsLea(code[m], insn::kRcx)) {
            if (LeavesLine(code[m]) || insn::Clobbers(code[m], insn::kRax)) break;
            ++m;
        }
        if (m == code.size() || !insn::IsLea(code[m], insn::kRcx) || !code[m].IsMem(insn::kRax) || code[m].disp != -adjust)
            return fail("%s does not back the parent's reference up by the %lld its entity's is", where, static_cast<long long>(adjust));
    } else if (!InlineHudChain(code, owner, parent, adjust)) {
        return fail("%s at %s calls no leaf that reads its argument's entity, nor reads it inline", where, Hex(place).c_str());
    }
    if (owner > 0xFFFF || parent > 0xFFFF || adjust > 0xFFFF) return fail("%s reads fields too far out to be its own", where);
    out.place = place;
    out.owner = owner;
    out.parent = parent;
    out.adjust = adjust;
    return true;
}

std::vector<std::uint32_t> DiscoverRowWriters(const Image& img, const Analysis& an) {
    std::set<std::uint32_t> candidates;
    const cameraunlock::memory::pe::Section& t = img.Text();
    for (std::uint32_t at = t.rva; at + 3 <= t.rva + t.size; ++at) {
        const bool load = img.U8(at) == 0x49 && img.U8(at + 1) == 0x8B && img.U8(at + 2) == 0xD8;
        const bool store = img.U8(at) == 0x4C && img.U8(at + 1) == 0x89 && img.U8(at + 2) == 0xC3;
        if (!load && !store) continue;
        if (const std::uint32_t fn = an.PrimaryOf(at); fn && at - fn < 0x40) candidates.insert(fn);
    }
    std::vector<std::uint32_t> out;
    for (const std::uint32_t fn : candidates) {
        const Insns& code = an.Function(fn);
        bool keepsRows = false;
        for (const Insn& in : code) {
            if (in.rva - fn >= 0x40) break;
            if (insn::IsMovRegReg(in, kRbx, kR8)) keepsRows = true;
        }
        if (!keepsRows) continue;
        int runs = 0;
        std::uint16_t stored = 0;
        for (const Insn& in : code) {
            if (IsAnyCall(in)) {
                stored = 0;
                continue;
            }
            if (in.opcode != 0x0F || in.opcode2 != 0x11 || in.vex || !in.IsMem(kRbx) || in.disp < 0 || in.disp >= 0x40 || in.disp % 4)
                continue;
            stored |= static_cast<std::uint16_t>(1u << (in.disp / 4));
            if (stored == 0xFFFF) {
                ++runs;
                stored = 0;
            }
        }
        if (runs >= 2) out.push_back(fn);
    }
    return out;
}

}  // namespace uht::four_a
