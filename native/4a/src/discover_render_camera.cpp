// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Redux games: the render camera's update and its block, the player's
// eye, and where the hands and weapon are placed, drawn and swayed.

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

#include "discovery.h"
#include "game_fov.h"

namespace uht::four_a {
namespace {

namespace insn = cameraunlock::memory::x64::insn;
using namespace shape;

// The Redux block's frustum planes follow its view-projection, which is
// 0x40 bytes; the two builders fill them from it.
constexpr std::uint32_t kFrustumPastViewProjection = 0x40;

// A call to a static block's frustum builder (DiscoverRenderCamera).
struct FrustumCall {
    std::uint32_t fn = 0;
    std::uint32_t planes = 0;  // the frustum's RVA
    std::uint32_t build = 0, finish = 0;
    std::uint32_t mask = 0;
};

// mov r8d, imm32: 41 B8 imm32.
bool IsMovR8dImm(const Insn& in) { return in.opcode == 0xB8 && in.rex_b && !in.rex_w && in.has_imm; }

std::vector<FrustumCall> StaticFrustumCalls(const Image& img, const Analysis& an) {
    // lea rdx, [rip + m] with lea rcx, [rip + m + 0x40] close by, the only functions worth decoding.
    std::set<std::uint32_t> fns;
    const cameraunlock::memory::pe::Section& t = img.Text();
    const std::uint8_t leaRdx[] = {0x48, 0x8D, 0x15};
    for (const std::uint32_t at : img.Find(t, leaRdx, sizeof(leaRdx))) {
        const std::uint32_t m = at + 7 + img.U32(at + 3);
        for (std::uint32_t k = at >= 32 ? at - 32 : 0; k + 7 <= at + 39 && k + 7 <= t.rva + t.size; ++k)
            if (img.U8(k) == 0x48 && img.U8(k + 1) == 0x8D && img.U8(k + 2) == 0x0D && k + 7 + img.U32(k + 3) == m + kFrustumPastViewProjection) {
                if (const std::uint32_t fn = an.PrimaryOf(at)) fns.insert(fn);
                break;
            }
    }
    std::vector<FrustumCall> out;
    for (const std::uint32_t fn : fns) {
        const Insns& code = an.Function(fn);
        std::optional<std::uint32_t> rcx, rdx, r8;
        for (std::size_t k = 0; k < code.size(); ++k) {
            const Insn& in = code[k];
            if (in.vex) {
                rcx = rdx = r8 = std::nullopt;
                continue;
            }
            if (insn::IsCall(in) && in.relative) {
                if (rcx && rdx && r8 && *rcx == *rdx + kFrustumPastViewProjection && img.Data().Contains(*rdx, 0x80) && k + 2 < code.size()) {
                    const Insn &lea = code[k + 1], &call = code[k + 2];
                    if (insn::IsLea(lea, insn::kRcx) && lea.IsRipRelative() && lea.RipTarget() == *rcx && insn::IsCall(call) && call.relative)
                        out.push_back({fn, *rcx, in.target, call.target, *r8});
                }
                rcx = rdx = r8 = std::nullopt;
                continue;
            }
            if (LeavesLine(in)) {
                rcx = rdx = r8 = std::nullopt;
                continue;
            }
            const std::uint8_t* bytes = img.At(in.rva);
            if (insn::IsLea(in, insn::kRcx) && in.IsRipRelative()) rcx = in.RipTarget();
            else if (MayWrite(bytes, in, insn::kRcx)) rcx = std::nullopt;
            if (insn::IsLea(in, insn::kRdx) && in.IsRipRelative()) rdx = in.RipTarget();
            else if (MayWrite(bytes, in, insn::kRdx)) rdx = std::nullopt;
            if (IsMovR8dImm(in)) r8 = static_cast<std::uint32_t>(in.imm);
            else if (MayWrite(bytes, in, kR8)) r8 = std::nullopt;
        }
    }
    return out;
}

// The fields of its first argument a function copies its second, third and
// fourth (the position, forward and up) into: a load off the argument's
// pointer, unchanged, stored into the object. Each argument may first be
// kept in a register the function's calls leave alone.
bool StoredArguments(const Image& img, const Insns& code, std::uint32_t (&fields)[3]) {
    int object[16], argument[16], gpr[16], xmm[16];
    for (int r = 0; r < 16; ++r) object[r] = 0, argument[r] = gpr[r] = xmm[r] = -1;
    object[insn::kRcx] = 1;
    argument[insn::kRdx] = 0, argument[kR8] = 1, argument[kR9] = 2;
    bool found[3] = {};
    for (const Insn& in : code) {
        if (in.vex || (LeavesLine(in) && !IsAnyCall(in))) break;
        const std::uint8_t* bytes = img.At(in.rva);
        if (in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16) {
            if (IsGprStore(in) && object[in.base] && gpr[in.reg] >= 0 && !found[gpr[in.reg]]) {
                fields[gpr[in.reg]] = static_cast<std::uint32_t>(in.disp);
                found[gpr[in.reg]] = true;
            }
            if (IsXmmStore(in) && object[in.base] && xmm[in.reg] >= 0 && !found[xmm[in.reg]]) {
                fields[xmm[in.reg]] = static_cast<std::uint32_t>(in.disp);
                found[xmm[in.reg]] = true;
            }
        }
        // What `in` leaves in its destination, worked out before it is cleared.
        int toObject = -1, toArgument = -1, argumentOf = -1;
        int toGpr = -1, gprOf = -1, toXmm = -1, xmmOf = -1;
        const int dst = insn::RegRegDst(in);
        if (dst != Insn::kNone)
            for (int src = 0; src < 16; ++src)
                if (insn::IsMovRegReg(in, dst, src) && in.rex_w) {
                    if (object[src]) toObject = dst;
                    if (argument[src] >= 0) toArgument = dst, argumentOf = argument[src];
                }
        const bool fromArgument = in.HasMemory() && in.index == Insn::kNone && in.disp == 0 && in.base >= 0 && in.base < 16 && argument[in.base] >= 0;
        if (IsGprLoad(in) && fromArgument) toGpr = in.reg, gprOf = argument[in.base];
        if (IsXmmLoad(in) && fromArgument) toXmm = in.reg, xmmOf = argument[in.base];
        for (int r = 0; r < 16; ++r)
            if (MayWrite(bytes, in, r)) object[r] = 0, argument[r] = gpr[r] = -1;
        // The xmm registers: a call may change xmm0 to xmm5, and an SSE
        // instruction other than a store writes the one in its reg field.
        if (IsAnyCall(in))
            for (int x = 0; x < 6; ++x) xmm[x] = -1;
        else if (in.map >= 1 && in.has_modrm && !IsXmmStore(in))
            xmm[in.reg] = -1;
        if (toObject >= 0) object[toObject] = 1;
        if (toArgument >= 0) argument[toArgument] = argumentOf;
        if (toGpr >= 0) gpr[toGpr] = gprOf;
        if (toXmm >= 0) xmm[toXmm] = xmmOf;
    }
    return found[0] && found[1] && found[2] && fields[0] != fields[1] && fields[1] != fields[2] && fields[0] != fields[2];
}

// How many bytes a store to memory writes: mov from a register or an
// immediate, and the SSE stores of a float, a double or a whole row. 0 for
// anything else.
std::uint32_t StoredBytes(const Insn& in) {
    if (in.vex || !in.HasMemory()) return 0;
    if (in.map == 0 && (in.opcode == 0x89 || in.opcode == 0xC7)) return in.rex_w ? 8 : in.opsize16 ? 2 : 4;
    if (in.map != 1) return 0;
    if (in.opcode2 == 0x29) return 16;                                          // movaps, movapd
    if (in.opcode2 == 0x11) return in.rep == 0xF3 ? 4 : in.rep == 0xF2 ? 8 : 16;  // movss, movsd, movups
    if (in.opcode2 == 0x7F && (in.opsize16 || in.rep == 0xF3)) return 16;        // movdqa, movdqu
    if (in.opcode2 == 0xD6 && in.opsize16) return 8;                             // movq
    return 0;
}

// The lowest RVA of the run of bytes a function stores through RIP-relative
// operands that reaches down from `top` with no byte missing.
std::uint32_t StoredRunDownFrom(const Insns& code, std::uint32_t top) {
    std::set<std::uint32_t> stored;
    for (const Insn& in : code)
        if (const std::uint32_t n = StoredBytes(in); n && in.IsRipRelative())
            for (std::uint32_t k = 0; k < n; ++k) stored.insert(in.RipTarget() + k);
    std::uint32_t low = top;
    while (low > 0 && stored.count(low - 1)) --low;
    return low;
}

// The fields a function loads off its first argument (or a copy of it) before
// it calls anything or leaves straight-line code.
std::set<std::int64_t> FieldsReadFirst(const Image& img, const Insns& code) {
    std::set<std::int64_t> out;
    bool object[16] = {};
    object[insn::kRcx] = true;
    for (const Insn& in : code) {
        if (in.vex || LeavesLine(in)) break;
        if ((IsXmmLoad(in) || IsGprLoad(in)) && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && object[in.base]) out.insert(in.disp);
        int to = -1;
        const int dst = insn::RegRegDst(in);
        if (dst != Insn::kNone && in.rex_w)
            for (int src = 0; src < 16; ++src)
                if (object[src] && insn::IsMovRegReg(in, dst, src)) to = dst;
        const std::uint8_t* bytes = img.At(in.rva);
        for (int r = 0; r < 16; ++r)
            if (MayWrite(bytes, in, r)) object[r] = false;
        if (to >= 0) object[to] = true;
    }
    return out;
}

}  // namespace

bool DiscoverRenderCamera(const Image& img, const Analysis& an, Pipeline& out, Fail& fail) {
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>, std::set<std::uint32_t>> builders;
    for (const FrustumCall& c : StaticFrustumCalls(img, an)) builders[{c.planes, c.build, c.finish, c.mask}].insert(c.fn);
    if (builders.size() != 1) return fail("%zu static blocks have their frustum built by one routine, not one", builders.size());
    const auto& [call, fns] = *builders.begin();
    const auto& [planes, build, finish, mask] = call;
    if (fns.size() != 2) return fail("%zu functions build the static block's frustum at %s, not two", fns.size(), Hex(planes).c_str());
    const std::uint32_t first = *fns.begin(), second = *std::next(fns.begin());
    std::uint32_t fields[3] = {}, other[3] = {};
    const bool firstStores = StoredArguments(img, an.Function(first), fields);
    const bool secondStores = StoredArguments(img, an.Function(second), other);
    if (firstStores == secondStores)
        return fail("%s of the two functions that build the frustum at %s copy three pointer arguments into their first", firstStores ? "both" : "neither",
                    Hex(planes).c_str());
    if (secondStores) std::copy(std::begin(other), std::end(other), std::begin(fields));
    const std::uint32_t update = firstStores ? second : first;
    const std::set<std::int64_t> read = FieldsReadFirst(img, an.Function(update));
    for (const std::uint32_t f : fields)
        if (!read.count(f))
            return fail("the render camera's update at %s does not read the camera's field +%s before its first call", Hex(update).c_str(), Hex(f).c_str());
    const std::uint32_t viewProjection = planes - kFrustumPastViewProjection;
    const std::uint32_t block = StoredRunDownFrom(an.Function(update), viewProjection);
    if (viewProjection - block != kBlockViewProjection)
        return fail("the render camera's update at %s stores the block from %s, %s below its view-projection, not +%s as its view is read",
                    Hex(update).c_str(), Hex(block).c_str(), Hex(viewProjection - block).c_str(), Hex(kBlockViewProjection).c_str());
    out = {};
    out.kind = BuilderKind::RenderCamera;
    out.viewBuilder = update;
    out.cameraBlock = block;
    out.cameraPosition = fields[0];
    out.cameraForward = fields[1];
    out.cameraUp = fields[2];
    out.frustum = planes - block;
    out.frustumBuild = build;
    out.frustumFinish = finish;
    out.frustumMask = mask;
    return true;
}

namespace {

// A copy of the camera block's bytes at +`row` through the function's
// argument `argument` (0 for its second, rdx; 1 for r8; 2 for r9) to +`disp`.
struct RowCopy {
    std::int64_t row;
    int argument;
    std::int64_t disp;
    auto operator<=>(const RowCopy&) const = default;
};

// What a function copies out of the block's first 0x40 bytes through its
// second to fourth arguments: an 8-byte movsd or a 4-byte mov loaded off
// [rip + block + row] and stored unchanged at [pointer + disp]. A register the
// function moves an argument into counts as that argument for the rest of it,
// since the code is read in address order and the eye's copies sit past the
// epilogue of the branch that asks the bones (0x2615A0).
std::set<RowCopy> BlockRowCopies(const Image& img, const Insns& code, std::uint32_t block) {
    int argument[16];
    std::int64_t gpr[16], xmm[16];
    for (int r = 0; r < 16; ++r) argument[r] = -1, gpr[r] = xmm[r] = -1;
    argument[insn::kRdx] = 0, argument[kR8] = 1, argument[kR9] = 2;
    std::set<RowCopy> out;
    for (const Insn& in : code) {
        if (in.vex) {
            for (int r = 0; r < 16; ++r) gpr[r] = xmm[r] = -1;
            continue;
        }
        const bool fromBlock = in.IsRipRelative() && in.RipTarget() >= block && in.RipTarget() < block + kBlockView;
        const bool throughArgument = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && argument[in.base] >= 0;
        if (throughArgument && IsMovsdStore(in) && xmm[in.reg] >= 0) out.insert({xmm[in.reg], argument[in.base], in.disp});
        if (throughArgument && IsGprStore(in) && !in.rex_w && gpr[in.reg] >= 0) out.insert({gpr[in.reg], argument[in.base], in.disp});
        int moved = -1;
        const int dst = insn::RegRegDst(in);
        if (dst != Insn::kNone && in.rex_w)
            for (int src = 0; src < 16; ++src)
                if (argument[src] >= 0 && insn::IsMovRegReg(in, dst, src)) moved = argument[src];
        const std::uint8_t* bytes = img.At(in.rva);
        for (int r = 0; r < 16; ++r)
            if (MayWrite(bytes, in, r)) gpr[r] = -1;
        if (IsAnyCall(in))
            for (int x = 0; x < 6; ++x) xmm[x] = -1;
        else if (in.map >= 1 && in.has_modrm && !IsMovsdStore(in) && !IsXmmStore(in))
            xmm[in.reg] = -1;
        // The store forms (0F 11 movups/movss/movsd, 0F 29 movaps) between registers write their rm.
        if (in.map == 1 && (in.opcode2 == 0x11 || in.opcode2 == 0x29) && in.has_modrm && !in.HasMemory() && in.rm < 16) xmm[in.rm] = -1;
        if (moved >= 0) argument[dst] = moved;
        if (fromBlock && IsMovsdLoad(in)) xmm[in.reg] = in.RipTarget() - block;
        if (fromBlock && IsGprLoad(in) && !in.rex_w) gpr[in.reg] = in.RipTarget() - block;
    }
    return out;
}

}  // namespace

bool FindEyeGetters(const Image& img, const Analysis& an, const Pipeline& pipeline, EyeGetters& out, BlockRows& rows, Fail& fail) {
    const std::uint32_t block = pipeline.cameraBlock;
    // The rows: what the update stores whole, 16 bytes on a 16-byte step, below the view.
    std::set<std::uint32_t> stored;
    for (const Insn& in : an.Function(pipeline.viewBuilder))
        if (StoredBytes(in) == 16 && in.IsRipRelative() && in.RipTarget() >= block && in.RipTarget() < block + kBlockView &&
            (in.RipTarget() - block) % 16 == 0)
            stored.insert(in.RipTarget() - block);
    if (stored.size() != 4)
        return fail("the render camera's update at %s stores %zu whole rows of the block below its view, not four", Hex(pipeline.viewBuilder).c_str(),
                    stored.size());
    std::set<std::uint32_t> fns;
    for (const std::uint32_t row : stored) fns.merge(FunctionsReading(an, block + row));
    // A row copied whole through argument `argument`: its first 8 bytes and its third float.
    const auto copiesRow = [](const std::set<RowCopy>& copies, std::uint32_t row, int argument) {
        return copies.count({row, argument, 0}) && copies.count({row + 8, argument, 8});
    };
    struct Eye {
        std::uint32_t fn, position, forward;
    };
    std::vector<Eye> eyes;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> frames;  // (function, right)
    for (const std::uint32_t fn : fns) {
        const std::set<RowCopy> copies = BlockRowCopies(img, an.Function(fn), block);
        for (const std::uint32_t p : stored)
            for (const std::uint32_t f : stored)
                if (p != f && copiesRow(copies, p, 0) && copiesRow(copies, f, 1)) eyes.push_back({fn, p, f});
        for (const std::uint32_t r : stored)
            if (copiesRow(copies, r, 2)) frames.push_back({fn, r});
    }
    if (eyes.size() != 1)
        return fail("%zu functions copy two of the camera block's rows, a position and a forward, through their second and third arguments, not one",
                    eyes.size());
    if (frames.size() != 1) return fail("%zu functions copy a row of the camera block, the right, through their fourth argument, not one", frames.size());
    const Eye& eye = eyes[0];
    const std::uint32_t right = frames[0].second;
    if (right == eye.position || right == eye.forward)
        return fail("the camera block's row at +%s is copied both as the right and as the eye's position or forward", Hex(right).c_str());
    stored.erase(eye.position);
    stored.erase(eye.forward);
    stored.erase(right);
    out = {eye.fn, frames[0].first};
    rows = {eye.position, eye.forward, *stored.begin(), right};
    return true;
}

namespace {

// movaps xmm, [rip + static] (0F 28, no prefix).
bool IsMovapsRip(const Insn& in) { return !in.vex && in.map == 1 && in.opcode2 == 0x28 && in.rep == 0 && !in.opsize16 && in.IsRipRelative(); }

// movss (0F 10) or mulss (0F 59) into xmm0 from memory, F3 prefixed.
bool IsScalarIntoXmm0(const Insn& in, std::uint8_t op2) {
    return !in.vex && in.map == 1 && in.opcode2 == op2 && in.rep == 0xF3 && in.HasMemory() && in.reg == 0;
}
}  // namespace

bool FindHudPlacement(const Image& img, const Analysis& an, std::uint32_t block, const BlockRows& blockRows, HudPlacement& out, Fail& fail) {
    // The furthest the block's fields were seen read (+0x38C, metro.exe 2026 Steam build), rounded up.
    constexpr std::uint32_t kBlockSpan = 0x400;
    const std::set<std::uint32_t> readsUp = FunctionsReading(an, block + blockRows.up);
    std::set<std::uint32_t> both;
    for (const std::uint32_t fn : FunctionsReading(an, block + blockRows.right))
        if (readsUp.count(fn)) both.insert(fn);
    std::vector<HudPlacement> found;
    for (const std::uint32_t fn : both) {
        std::set<std::uint32_t> rows;
        for (const Insn& in : an.Function(fn)) {
            if (IsMovapsRip(in)) {
                const std::uint32_t t = in.RipTarget();
                // The block's own matrices (its view at +0x40 on, read by the copier and the update) are not the hud's.
                if ((t < block || t >= block + kBlockSpan) && img.Data().Contains(t, 16)) rows.insert(t);
                continue;
            }
            if (!IsAnyCall(in)) continue;
            const bool direct = in.opcode == 0xE8 && in.relative;
            bool matrix = false;
            for (const std::uint32_t s : rows) matrix = matrix || (rows.count(s + 0x10) && rows.count(s + 0x20) && rows.count(s + 0x30));
            if (direct && matrix) found.push_back({fn, in.target, in.rva + in.len});
            rows.clear();
        }
    }
    if (found.size() != 1)
        return fail("%zu calls follow a four-row static matrix in functions that read the camera block's right and up, not one", found.size());
    out = found[0];
    return true;
}

bool FindHudFov(const Image& img, const Analysis& an, HudFov& out, Fail& fail) {
    constexpr double kHalfDegree = ::cameraunlock::camera::fov::kHalfDegToRad;
    const cameraunlock::memory::pe::Section& rdata = img.Rdata();
    std::vector<HudFov> found;
    for (std::uint32_t at = rdata.rva; at + 4 <= rdata.rva + rdata.size; at += 4) {
        float f;
        std::memcpy(&f, img.At(at), 4);
        // The compiler's constant is a float off the double by an ulp.
        if (!(std::fabs(f - kHalfDegree) <= kHalfDegree * 1e-6)) continue;
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(at)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn) continue;
            const Insns& code = an.Function(fn);
            const std::size_t i = Analysis::IndexOf(code, r.site);
            if (i >= code.size() || i + 1 >= code.size() || !IsScalarIntoXmm0(code[i], 0x59)) continue;
            if (!(code[i + 1].opcode == 0xE8 && code[i + 1].relative)) continue;
            // Back from the multiply: the xmm0 chain, past what leaves it alone.
            std::vector<const Insn*> chain;
            for (std::size_t k = i; k-- > 0 && chain.size() < 4;) {
                if (!MayWriteXmm(code[k], 0)) continue;
                const bool wanted = chain.size() < 3 ? IsScalarIntoXmm0(code[k], 0x59) : IsScalarIntoXmm0(code[k], 0x10);
                if (!wanted) break;
                chain.push_back(&code[k]);
            }
            if (chain.size() != 4) continue;
            const Insn &field = *chain[0], &item = *chain[1], &scale = *chain[2], &camera = *chain[3];
            if (field.IsRipRelative() || !item.IsRipRelative() || !scale.IsRipRelative() || !camera.IsRipRelative()) continue;
            if (!img.Data().Contains(item.RipTarget(), 4) || !img.Data().Contains(camera.RipTarget(), 4) || !rdata.Contains(scale.RipTarget(), 4))
                continue;
            found.push_back({camera.RipTarget(), scale.RipTarget(), item.RipTarget()});
        }
    }
    if (found.size() != 1) return fail("%zu FOVs are multiplied by a static, a constant and another static into pi/360 before a call, not one", found.size());
    out = found[0];
    return true;
}

bool FindHudSway(const Analysis& an, std::uint32_t block, const BlockRows& rows, std::uint32_t manager, HudSway& out, Fail& fail) {
    // A field off one base register, and which of the block's row's three floats (0 to 2) met it.
    struct Use {
        int base;
        std::int64_t field;
        int component;
    };
    std::vector<Use> forwardUses, positionUses;
    // Each xmm register's block offset plus one, while it holds a float loaded off the block's rows; else 0.
    std::array<std::uint32_t, 16> loaded{};
    std::vector<std::pair<int, std::int64_t>> wholeLoads, pairStores;
    for (const Insn& in : an.Function(manager)) {
        if (!in.vex && in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF3 && in.IsRipRelative() && in.RipTarget() >= block &&
            in.RipTarget() < block + kBlockView) {
            loaded[in.reg] = in.RipTarget() - block + 1;
            continue;
        }
        if (!in.vex && in.map == 1 && in.opcode2 == 0x28 && in.rep == 0 && !in.opsize16 && in.has_modrm && in.mod == 3) {
            loaded[in.reg] = loaded[in.rm];
            continue;
        }
        const bool mul = IsSseOffBase(in, 0xF3, 0x59), sub = IsSseOffBase(in, 0xF3, 0x5C);
        if (mul || sub) {
            const std::uint32_t row = mul ? rows.right : rows.position, from = loaded[in.reg];
            if (from > row && from <= row + 12 && (from - 1 - row) % 4 == 0) {
                const int k = static_cast<int>((from - 1 - row) / 4);
                (mul ? forwardUses : positionUses).push_back({in.base, in.disp - 4 * k, k});
            }
        }
        if (IsSseOffBase(in, 0, 0x10)) wholeLoads.push_back({in.base, in.disp});
        if (IsSseOffBase(in, 0xF2, 0x11)) pairStores.push_back({in.base, in.disp});
        for (int r = 0; r < 16; ++r)
            if (MayWriteXmm(in, r)) loaded[r] = 0;
    }
    // The fields met by all three floats of a row, off one base.
    const auto whole = [](const std::vector<Use>& uses) {
        std::set<std::pair<int, std::int64_t>> out;
        for (const Use& u : uses) {
            std::set<int> parts;
            for (const Use& v : uses)
                if (v.base == u.base && v.field == u.field) parts.insert(v.component);
            if (parts.size() == 3) out.insert({u.base, u.field});
        }
        return out;
    };
    const auto forwards = whole(forwardUses), positions = whole(positionUses);
    if (forwards.size() != 1)
        return fail("%zu fields of the hud manager are multiplied by all three floats of the block's right, not one", forwards.size());
    if (positions.size() != 1)
        return fail("%zu fields of the hud manager are taken from all three floats of the block's position, not one", positions.size());
    const auto [base, forward] = *forwards.begin();
    const auto [positionBase, position] = *positions.begin();
    if (positionBase != base) return fail("the hud manager's last forward and last position are fields off two registers");
    const auto apart = [](std::int64_t a, std::int64_t b) { return a + 12 <= b || b + 12 <= a; };
    std::set<std::int64_t> lags;
    for (const auto& load : wholeLoads)
        if (load.first == base && apart(load.second, forward) && apart(load.second, position) &&
            std::find(pairStores.begin(), pairStores.end(), load) != pairStores.end())
            lags.insert(load.second);
    if (lags.size() != 1)
        return fail("%zu fields of the hud manager are loaded as a whole row and stored back with movsd, not one", lags.size());
    const std::int64_t lag = *lags.begin();
    // Fields of the manager itself: a negative or huge displacement is something else.
    for (const std::int64_t field : {lag, forward, position})
        if (field <= 0 || field > 0xFFFF) return fail("the hud manager's record has a field at %lld, not one of its own", static_cast<long long>(field));
    out = {static_cast<std::uint32_t>(lag), static_cast<std::uint32_t>(forward), static_cast<std::uint32_t>(position)};
    return true;
}

namespace {

// [base + disp] with no index, off a register.
bool OffRegister(const Insn& in) { return in.HasMemory() && !in.IsRipRelative() && in.base != Insn::kNone && in.index == Insn::kNone; }

// The functions that read a float of exactly `value` in .rdata.
std::set<std::uint32_t> FunctionsReadingFloat(const Image& img, const Analysis& an, float value) {
    std::set<std::uint32_t> fns;
    const cameraunlock::memory::pe::Section& rdata = img.Rdata();
    for (std::uint32_t at = rdata.rva; at + 4 <= rdata.rva + rdata.size; at += 4) {
        float f;
        std::memcpy(&f, img.At(at), 4);
        if (f != value) continue;
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(at))
            if (const std::uint32_t fn = an.PrimaryOf(r.site)) fns.insert(fn);
    }
    return fns;
}

// The widget field and its loader: the first direct call after the section's
// name that is made with rcx loaded off a register plus a field.
bool WidgetField(const Analysis& an, const char* section, std::uint32_t loader, std::uint32_t name, std::int64_t& widget, Fail& fail) {
    const Insns& code = an.Function(loader);
    std::size_t i = 0;
    while (i < code.size() && !(code[i].IsRipRelative() && code[i].RipTarget() == name)) ++i;
    std::optional<std::int64_t> field;
    for (++i; i < code.size(); ++i) {
        const Insn& in = code[i];
        if (insn::IsMovRegFromMem(in, insn::kRcx) && OffRegister(in) && in.disp > 0) {
            field = in.disp;
            continue;
        }
        if (insn::IsCall(in)) {
            if (field) {
                widget = *field;
                return true;
            }
            continue;
        }
        if (field && insn::Clobbers(in, insn::kRcx)) field.reset();
    }
    return fail("the function naming \"%s\" at %s makes no call with rcx loaded off a field after it", section, Hex(loader).c_str());
}

// Whether a call at `site` is made with rcx = [reg + widget].
bool CalledWithWidget(const Analysis& an, std::uint32_t site, std::int64_t widget) {
    const cameraunlock::memory::x64::Chunk* chunk = an.ChunkAt(site);
    if (!chunk) return false;
    const Insns& code = an.Function(chunk->primary);
    const std::size_t idx = Analysis::IndexOf(code, site);
    if (idx == SIZE_MAX) return false;
    for (std::size_t i = idx; i-- > 0 && code[i].rva >= chunk->begin && idx - i <= 32;) {
        const Insn& in = code[i];
        if (!insn::Clobbers(in, insn::kRcx)) continue;
        return insn::IsMovRegFromMem(in, insn::kRcx) && OffRegister(in) && in.disp == widget;
    }
    return false;
}

// Whether `fn` stores edx, r8d and r9d side by side off rcx as it was handed
// them, and where.
std::optional<std::uint32_t> StoresThreeArguments(const Analysis& an, std::uint32_t fn) {
    constexpr int kRdx = 2;
    std::map<int, std::set<std::int64_t>> stored;
    std::set<int> held{kRdx, shape::kR8, shape::kR9};
    for (const Insn& in : an.Function(fn)) {
        if (shape::IsGprStore(in) && !in.rex_w && in.IsMem(insn::kRcx) && held.count(in.reg)) stored[in.reg].insert(in.disp);
        if (insn::Clobbers(in, insn::kRcx)) break;
        for (auto r = held.begin(); r != held.end();) r = insn::Clobbers(in, *r) ? held.erase(r) : std::next(r);
    }
    std::optional<std::uint32_t> at;
    for (const std::int64_t d : stored[kRdx]) {
        if (d <= 0 || d > 0xFFFF || !stored[shape::kR8].count(d + 4) || !stored[shape::kR9].count(d + 8)) continue;
        if (at) return std::nullopt;
        at = static_cast<std::uint32_t>(d);
    }
    return at;
}

bool FindViewportSetter(const Image& img, const Analysis& an, Crosshair& out, Fail& fail) {
    constexpr std::uint32_t kViewportCommand = 0x7000000A;
    const cameraunlock::memory::pe::Section& text = img.Text();
    std::set<std::uint32_t> writers;
    for (std::uint32_t at = text.rva; at + 4 <= text.rva + text.size; ++at) {
        std::uint32_t v;
        std::memcpy(&v, img.At(at), 4);
        if (v != kViewportCommand) continue;
        if (const std::uint32_t fn = an.PrimaryOf(at)) writers.insert(fn);
    }
    std::set<std::uint32_t> setters;
    for (const std::uint32_t fn : writers)
        if (const std::optional<std::uint32_t> field = StoresThreeArguments(an, fn)) {
            setters.insert(fn);
            out.setViewport = fn;
            out.viewport = *field;
        }
    if (setters.size() != 1)
        return fail("%zu of the %zu functions that write the viewport command store its x, y and width in the object they are handed, not one",
                    setters.size(), writers.size());
    std::set<std::uint32_t> contexts;
    for (const cameraunlock::memory::x64::Ref& r : an.RelTo(out.setViewport)) {
        const cameraunlock::memory::x64::Chunk* chunk = an.ChunkAt(r.site);
        if (!chunk) continue;
        const Insns& code = an.Function(chunk->primary);
        const std::size_t idx = Analysis::IndexOf(code, r.site);
        if (idx == SIZE_MAX) continue;
        for (std::size_t i = idx; i-- > 0 && code[i].rva >= chunk->begin;) {
            if (!insn::Clobbers(code[i], insn::kRcx)) continue;
            if (insn::IsLea(code[i], insn::kRcx) && code[i].IsRipRelative()) contexts.insert(code[i].RipTarget());
            break;
        }
    }
    if (contexts.size() != 1)
        return fail("the viewport's setter at %s is handed %zu static objects, not one", Hex(out.setViewport).c_str(), contexts.size());
    out.context = *contexts.begin();
    return true;
}

// The draw's ticks in `fn`: one callee handed rcx = lea [base + element] for
// two or more elements, and the one place in each element both of whose
// floats the function stores off the same base.
std::optional<Crosshair> CrosshairDraw(const Analysis& an, std::uint32_t fn) {
    struct Call {
        int base;
        std::int64_t element;
        std::uint32_t ret;
    };
    std::map<std::uint32_t, std::vector<Call>> calls;
    std::set<std::pair<int, std::int64_t>> stores;
    std::optional<std::pair<int, std::int64_t>> rcx;
    for (const Insn& in : an.Function(fn)) {
        if (insn::IsLea(in, insn::kRcx) && OffRegister(in)) {
            rcx = {in.base, in.disp};
            continue;
        }
        if (insn::IsCall(in)) {
            if (rcx) calls[in.target].push_back({rcx->first, rcx->second, in.rva + in.len});
            rcx.reset();
            continue;
        }
        if (IsXmmStore(in) && in.rep == 0xF3 && OffRegister(in)) stores.insert({in.base, in.disp});
        if (rcx && insn::Clobbers(in, insn::kRcx)) rcx.reset();
    }
    std::vector<Crosshair> found;
    for (const auto& [callee, list] : calls) {
        std::map<int, std::set<std::int64_t>> elements;
        for (const Call& c : list) elements[c.base].insert(c.element);
        for (const auto& [base, ks] : elements) {
            // Each element drawn once, by its own call.
            std::size_t callsOff = 0;
            for (const Call& c : list) callsOff += c.base == base;
            if (ks.size() < 2 || callsOff != ks.size()) continue;
            std::set<std::int64_t> places;
            for (const auto& [b, d] : stores) {
                const std::int64_t p = d - *ks.begin();
                if (b != base || p <= 0 || p > 0xFFFF) continue;
                bool all = true;
                for (const std::int64_t k : ks) all = all && stores.count({base, k + p}) && stores.count({base, k + p + 4});
                if (all) places.insert(p);
            }
            if (places.size() != 1) continue;
            Crosshair x;
            x.elementDraw = callee;
            for (const Call& c : list)
                if (c.base == base) x.returns.push_back(c.ret);
            found.push_back(std::move(x));
        }
    }
    if (found.size() != 1) return std::nullopt;
    return found[0];
}

}  // namespace

bool FindCrosshair(const Image& img, const Analysis& an, Crosshair& out, Fail& fail) {
    constexpr float kHalfWidth = 512.0f, kHalfHeight = 384.0f;
    std::uint32_t loader = 0, name = 0;
    if (!FunctionReferencing(img, an, "ui.ui_crosshair", loader, name, fail)) return false;
    std::int64_t widget = 0;
    if (!WidgetField(an, "ui.ui_crosshair", loader, name, widget, fail)) return false;
    const std::set<std::uint32_t> wide = FunctionsReadingFloat(img, an, kHalfWidth);
    std::vector<Crosshair> found;
    for (const std::uint32_t fn : FunctionsReadingFloat(img, an, kHalfHeight)) {
        if (!wide.count(fn)) continue;
        std::optional<Crosshair> draw = CrosshairDraw(an, fn);
        if (!draw) continue;
        std::set<std::uint32_t> callers;
        for (const cameraunlock::memory::x64::Ref& r : an.RelTo(fn))
            if (CalledWithWidget(an, r.site, widget)) callers.insert(an.PrimaryOf(r.site));
        if (callers.empty()) continue;
        // More than one leaves the prompt without the function it is drawn in.
        if (callers.size() == 1) draw->drawnIn = *callers.begin();
        found.push_back(std::move(*draw));
    }
    if (found.size() != 1)
        return fail("%zu functions read 512 and 384, draw two or more elements through one call each and are handed the widget at +%s, not one",
                    found.size(), Hex(static_cast<std::uint32_t>(widget)).c_str());
    if (!FindViewportSetter(img, an, found[0], fail)) return false;
    out = std::move(found[0]);
    return true;
}

bool FindUsePrompt(const Image& img, const Analysis& an, const Crosshair& crosshair, UsePrompt& out, Fail& fail) {
    constexpr const char* kSection = "ui.ui_use_objects_icons";
    if (!crosshair.drawnIn) return fail("no one function draws the hud's crosshair, so its other widgets' draws are unknown");
    std::uint32_t loader = 0, name = 0;
    if (!FunctionReferencing(img, an, kSection, loader, name, fail)) return false;
    std::int64_t widget = 0;
    if (!WidgetField(an, kSection, loader, name, widget, fail)) return false;
    std::set<std::uint32_t> draws;
    for (const Insn& in : an.Function(crosshair.drawnIn))
        if (insn::IsCall(in) && CalledWithWidget(an, in.rva, widget)) draws.insert(in.target);
    if (draws.size() != 1)
        return fail("the hud's draw at %s hands the widget at +%s to %zu functions, not one", Hex(crosshair.drawnIn).c_str(),
                    Hex(static_cast<std::uint32_t>(widget)).c_str(), draws.size());
    out = {*draws.begin()};
    return true;
}

namespace {

// Whether `fn` is the pick's camera, as FindPickCamera says.
bool IsPickCamera(const Image& img, const Analysis& an, std::uint32_t fn, const Pipeline& pipeline, const BlockRows& rows) {
    constexpr int kPlanes = 0, kPosition = 1, kForward = 2;
    int argument[16], loaded[16];
    for (int r = 0; r < 16; ++r) argument[r] = loaded[r] = -1;
    argument[insn::kRdx] = kPlanes, argument[kR8] = kPosition, argument[kR9] = kForward;
    bool position = false, forward = false, built = false;
    std::set<std::uint32_t> view;
    for (const Insn& in : an.Function(fn)) {
        if (in.vex) return false;
        const bool row = IsMovapsRip(in) && in.RipTarget() >= pipeline.cameraBlock && in.RipTarget() < pipeline.cameraBlock + kBlockProjection;
        const std::uint32_t at = row ? in.RipTarget() - pipeline.cameraBlock : 0;
        if (row && at >= kBlockView) view.insert(at);
        if (IsXmmStore(in) && in.rep == 0 && in.index == Insn::kNone && in.disp == 0 && in.base >= 0 && in.base < 16) {
            position = position || (argument[in.base] == kPosition && loaded[in.reg] == static_cast<int>(rows.position));
            forward = forward || (argument[in.base] == kForward && loaded[in.reg] == static_cast<int>(rows.forward));
        }
        if (insn::IsCall(in) && in.relative && in.target == pipeline.frustumBuild) built = built || argument[insn::kRcx] == kPlanes;
        int moved = -1;
        const int dst = insn::RegRegDst(in);
        if (dst != Insn::kNone && in.rex_w)
            for (int src = 0; src < 16; ++src)
                if (argument[src] >= 0 && insn::IsMovRegReg(in, dst, src)) moved = argument[src];
        for (int r = 0; r < 16; ++r) {
            if (MayWrite(img.At(in.rva), in, r)) argument[r] = -1;
            if (MayWriteXmm(in, r) || (IsAnyCall(in) && r < 6)) loaded[r] = -1;
        }
        if (moved >= 0) argument[dst] = moved;
        if (row) loaded[in.reg] = static_cast<int>(at);
    }
    return position && forward && built && view == std::set<std::uint32_t>{kBlockView, kBlockView + 0x10, kBlockView + 0x20, kBlockView + 0x30};
}

}  // namespace

bool FindPickCamera(const Image& img, const Analysis& an, const Pipeline& pipeline, const BlockRows& rows, PickCamera& out, Fail& fail) {
    std::set<std::uint32_t> builders;
    for (const cameraunlock::memory::x64::Ref& r : an.RelTo(pipeline.frustumBuild))
        if (const std::uint32_t fn = an.PrimaryOf(r.site)) builders.insert(fn);
    std::vector<std::uint32_t> found;
    for (const std::uint32_t fn : builders)
        if (IsPickCamera(img, an, fn, pipeline, rows)) found.push_back(fn);
    if (found.size() != 1)
        return fail("%zu of the %zu functions that build a frustum hand out the block's position and forward with one made of its view, not one",
                    found.size(), builders.size());
    out = {found[0]};
    return true;
}

bool FindLookRay(const Image& img, const Analysis& an, std::uint32_t block, const BlockRows& rows, LookRay& out, Fail& fail) {
    std::set<std::uint32_t> focus;
    const std::set<std::uint32_t> readsPosition = FunctionsReading(an, block + rows.position);
    for (const std::uint32_t fn : FunctionsReading(an, block + rows.forward))
        if (readsPosition.count(fn)) focus.insert(fn);
    std::set<std::uint32_t> nothings, candidates;
    const cameraunlock::memory::pe::Section& rdata = img.Rdata();
    for (std::uint32_t at = (rdata.rva + 15) & ~15u; at + 16 <= rdata.rva + rdata.size; at += 16) {
        float row[4];
        std::memcpy(row, img.At(at), sizeof(row));
        if (std::all_of(std::begin(row), std::end(row), [](float f) { return f == std::numeric_limits<float>::max(); })) nothings.insert(at);
    }
    for (const std::uint32_t at : nothings) candidates.merge(FunctionsReading(an, at));
    std::vector<LookRay> found;
    std::set<std::size_t> starts;
    for (const std::uint32_t fn : candidates) {
        bool self[16] = {}, nothing[16] = {}, focuses = false;
        self[insn::kRcx] = true;
        struct Held {
            std::uint32_t holder = 0;
            std::uint32_t object = 0;
            int loads = 0;
        } held[16];
        std::set<std::array<std::uint32_t, 3>> origins;
        std::set<std::int64_t> cleared, set;
        for (const Insn& in : an.Function(fn)) {
            if (in.vex) break;
            if (insn::IsCall(in) && focus.count(in.target)) focuses = true;
            if (IsXmmStore(in) && in.rep == 0 && OffRegister(in) && in.base < 16 && self[in.base] && in.disp > 0 && in.disp <= 0xFFFF)
                (nothing[in.reg] ? cleared : set).insert(in.disp);
            // movups xmm, [object + origin]
            if (in.map == 1 && in.opcode2 == 0x10 && in.rep == 0 && !in.opsize16 && OffRegister(in) && in.base < 16 && held[in.base].loads == 2 &&
                in.disp > 0 && in.disp <= 0xFFFF)
                origins.insert({held[in.base].holder, held[in.base].object, static_cast<std::uint32_t>(in.disp)});
            Held follows;
            int loaded = -1;
            for (int r = 0; r < 16; ++r)
                if (insn::IsMovRegFromMem(in, r)) loaded = r;
            if (loaded >= 0 && in.IsRipRelative()) follows = {in.RipTarget(), 0, 1};
            else if (loaded >= 0 && OffRegister(in) && in.base < 16 && held[in.base].loads == 1 && in.disp > 0 && in.disp <= 0xFFFF)
                follows = {held[in.base].holder, static_cast<std::uint32_t>(in.disp), 2};
            // movaps or movdqa xmm, [rip + row]
            const bool loads = in.map == 1 && in.IsRipRelative() && nothings.count(in.RipTarget()) &&
                               (in.opcode2 == 0x28 || (in.opcode2 == 0x6F && in.opsize16));
            int moved = -1;
            const int dst = insn::RegRegDst(in);
            if (dst != Insn::kNone && in.rex_w)
                for (int src = 0; src < 16; ++src)
                    if (self[src] && insn::IsMovRegReg(in, dst, src)) moved = dst;
            for (int r = 0; r < 16; ++r) {
                if (MayWrite(img.At(in.rva), in, r)) self[r] = false, held[r] = {};
                if (MayWriteXmm(in, r) || (IsAnyCall(in) && r < 6)) nothing[r] = false;
            }
            if (moved >= 0) self[moved] = true;
            if (loads) nothing[in.reg] = true;
            if (follows.loads) held[loaded] = follows;
        }
        if (!focuses) continue;
        LookRay ray{fn};
        if (origins.size() == 1) {
            const auto& [holder, object, origin] = *origins.begin();
            ray.holder = holder, ray.object = object, ray.origin = origin;
        }
        for (const std::int64_t field : cleared)
            if (set.count(field)) {
                ray.point = static_cast<std::uint32_t>(field);
                found.push_back(ray);
                starts.insert(origins.size());
            }
    }
    if (found.size() != 1)
        return fail("%zu fields of a function's own object are given both a row of FLT_MAX and a point where it calls the camera's focus, not one",
                    found.size());
    if (*starts.begin() > 1) return fail("%s loads %zu rows off two pointers from a static, so where else it starts is not told", Hex(found[0].look).c_str(), *starts.begin());
    out = found[0];
    return true;
}

}  // namespace uht::four_a
