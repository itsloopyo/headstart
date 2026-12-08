// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace uht::creation::code {

namespace {

// A scalar single-precision op that reads its memory operand: movss, sqrtss,
// addss, mulss, subss, minss, divss, maxss (legacy or VEX), comiss, ucomiss.
bool ReadsFloat(const Insn& in) {
    if (!in.HasMemory() || in.map != 1) return false;
    if (in.rep == 0xF3) {
        switch (in.opcode2) {
            case 0x10: case 0x51: case 0x58: case 0x59: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
                return true;
            default:
                return false;
        }
    }
    return in.rep == 0 && !in.opsize16 && !in.vex66 && (in.opcode2 == 0x2E || in.opcode2 == 0x2F);
}

// How many bytes of floats a store writes: movss 4, movsd 8, movups or movaps 16.
std::size_t FloatStoreBytes(const Insn& in) {
    if (!in.HasMemory() || in.map != 1) return 0;
    if (in.opcode2 == 0x11 && in.rep == 0xF3) return 4;
    if (in.opcode2 == 0x11 && in.rep == 0xF2) return 8;
    if ((in.opcode2 == 0x11 || in.opcode2 == 0x29) && in.rep == 0 && !in.opsize16 && !in.vex66) return 16;
    return 0;
}

// The offsets into the object handed in rcx at which `body` reads a float,
// and those it stores floats at, by the dword, as it is followed in a
// straight line.
void FloatsOffObject(const Insns& body, std::set<std::int64_t>& reads, std::set<std::int64_t>& stores) {
    Regs regs = Regs::Entry();
    for (const Insn& in : body) {
        if (in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base]) {
            const std::int64_t at = *regs.off[in.base] + in.disp;
            if (ReadsFloat(in)) reads.insert(at);
            for (std::size_t b = 0; b < FloatStoreBytes(in); b += 4) stores.insert(at + static_cast<std::int64_t>(b));
        }
        regs.Step(in);
    }
}

// The starts of the runs of exactly `n` dwords one after another in `at`, a
// longer run being some other member next to the one looked for.
std::set<std::int64_t> Runs(const std::set<std::int64_t>& at, int n) {
    std::set<std::int64_t> out;
    for (auto it = at.begin(); it != at.end();) {
        const std::int64_t start = *it;
        std::int64_t end = start;
        while (++it != at.end() && *it == end + 4) end = *it;
        if (start > 0 && (end - start) / 4 + 1 == n) out.insert(start);
    }
    return out;
}

bool Covers(const std::set<std::int64_t>& at, std::int64_t start, int n) {
    for (int k = 0; k < n; ++k)
        if (!at.count(start + 4 * k)) return false;
    return true;
}

}  // namespace

bool FindFrustum(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::int64_t> starts;
    for (const std::uint32_t fn : Virtuals(img, vtable)) {
        std::set<std::int64_t> reads, stores;
        FloatsOffObject(an.Body(fn), reads, stores);
        for (const std::int64_t s : Runs(reads, 6)) starts.insert(s);
    }
    if (starts.size() != 1)
        return fail("frustum: expected one run of six floats %s's virtuals read off the camera, found %zu (%s)", cls.c_str(), starts.size(),
                    List(starts).c_str());
    at = static_cast<std::uint64_t>(*starts.begin());
    return true;
}

bool FindWorldToCam(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t frustumAt, std::uint64_t& at,
                    Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::uint32_t> fns;
    for (const std::uint32_t fn : Virtuals(img, vtable)) {
        fns.insert(fn);
        for (const auto& [k, site] : Calls(an.Body(fn)))
            if (site.regs.off[kRcx] && *site.regs.off[kRcx] == 0) fns.insert(an.Body(fn)[k].target);
    }
    std::set<std::int64_t> starts;
    for (const std::uint32_t fn : fns) {
        if (!img.Text().Contains(fn)) continue;
        std::set<std::int64_t> reads, stores;
        FloatsOffObject(an.Body(fn), reads, stores);
        if (!Covers(reads, static_cast<std::int64_t>(frustumAt), 6)) continue;
        for (const std::int64_t s : Runs(stores, 16)) starts.insert(s);
    }
    if (starts.size() != 1)
        return fail("world to camera: expected one run of sixteen floats stored into the camera by a function reading %s's frustum at "
                    "+%s, found %zu (%s)",
                    cls.c_str(), Hex(frustumAt).c_str(), starts.size(), List(starts).c_str());
    at = static_cast<std::uint64_t>(*starts.begin());
    return true;
}

namespace {

// What `in` does to the xmm registers as the frustum's floats are followed:
// the register it loads a float of the object into, copies, adds or
// subtracts, or one it writes anything else into.
enum class FloatOp { kNone, kLoad, kCopy, kAdd, kSub, kOther };

FloatOp FloatOpOf(const Insn& in) {
    if (in.map == 0 || !in.has_modrm) return FloatOp::kNone;
    if (in.map != 1) return FloatOp::kOther;
    if (in.rep == 0xF3) {
        switch (in.opcode2) {
            case 0x10: return in.HasMemory() ? FloatOp::kLoad : FloatOp::kOther;
            case 0x11: return in.HasMemory() ? FloatOp::kNone : FloatOp::kOther;
            case 0x58: return FloatOp::kAdd;
            case 0x5C: return FloatOp::kSub;
            default: return FloatOp::kOther;
        }
    }
    if (in.rep == 0 && !in.opsize16 && !in.vex66 && in.opcode2 == 0x28 && !in.HasMemory() && !in.vex) return FloatOp::kCopy;
    // cmovcc, setcc, imul, movzx and the like write a general register.
    if ((in.opcode2 >= 0x40 && in.opcode2 <= 0x4F) || (in.opcode2 >= 0x80 && in.opcode2 <= 0xBF)) return FloatOp::kNone;
    // Stores to memory and compares leave the registers alone.
    if (((in.opcode2 == 0x11 || in.opcode2 == 0x29 || in.opcode2 == 0x2B) && in.HasMemory()) || in.opcode2 == 0x2E || in.opcode2 == 0x2F)
        return FloatOp::kNone;
    return FloatOp::kOther;
}

}  // namespace

bool FindFrustumPlanes(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t frustumAt, FrustumPlanes& out,
                       Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    // Each function with what its argument registers hold of the camera on
    // entry: a virtual is handed it in rcx; a callee whatever a virtual hands
    // it in rcx, rdx, r8 and r9 (Starfield's world update hands its
    // projection the frustum in r8).
    std::vector<std::pair<std::uint32_t, Regs>> fns;
    for (const std::uint32_t fn : Virtuals(img, vtable)) {
        fns.emplace_back(fn, Regs::Entry());
        const Insns& body = an.Body(fn);
        for (const auto& [k, site] : Calls(body)) {
            // A call, or a tail jump to another function (slot 52's on both FO4 builds).
            if (body[k].opcode != 0xE8 && !an.IsFunctionStart(body[k].target)) continue;
            Regs entry;
            for (const int r : {kRcx, kRdx, kR8, kR9}) entry.off[r] = site.regs.off[r];
            if (entry.off[kRcx] || entry.off[kRdx] || entry.off[kR8] || entry.off[kR9]) fns.emplace_back(body[k].target, entry);
        }
    }
    const std::int64_t first = static_cast<std::int64_t>(frustumAt), last = first + 4 * 5;
    std::set<std::pair<std::int64_t, std::int64_t>> sums, differences;  // sums unordered, differences (minuend, subtrahend)
    for (const auto& [fn, entry] : fns) {
        if (!img.Text().Contains(fn)) continue;
        Regs regs = entry;
        std::array<std::optional<std::int64_t>, 16> holds{};  // the frustum float an xmm register holds
        for (const Insn& in : an.Body(fn)) {
            const std::optional<std::int64_t> member =
                in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base]
                    ? std::optional<std::int64_t>(*regs.off[in.base] + in.disp)
                    : std::nullopt;
            const std::optional<std::int64_t> frustum = member && *member >= first && *member <= last && (*member - first) % 4 == 0
                                                            ? member
                                                            : std::nullopt;
            const int dst = in.reg & 15;
            const FloatOp op = FloatOpOf(in);
            if (insn::IsCall(in)) {
                holds.fill(std::nullopt);
            } else if (op == FloatOp::kLoad) {
                holds[dst] = frustum;
            } else if (op == FloatOp::kCopy) {
                holds[dst] = holds[in.rm & 15];
            } else if (op == FloatOp::kAdd || op == FloatOp::kSub) {
                // dst op= src; VEX forms take their first source from vvvv.
                const std::optional<std::int64_t> a = in.vex ? holds[in.vvvv & 15] : holds[dst];
                const std::optional<std::int64_t> b = in.HasMemory() ? frustum : holds[in.rm & 15];
                if (a && b && *a != *b) {
                    if (op == FloatOp::kAdd) sums.emplace(std::min(*a, *b), std::max(*a, *b));
                    else differences.emplace(*a, *b);
                }
                holds[dst].reset();
            } else if (op == FloatOp::kOther) {
                holds[dst].reset();
                // movups, movss and movaps from register to register write their r/m register.
                if (in.map == 1 && in.mod == 3 && (in.opcode2 == 0x11 || in.opcode2 == 0x29)) holds[in.rm & 15].reset();
            }
            regs.Step(in);
        }
    }
    std::set<std::int64_t> nears, minuends;
    for (const auto& [minuend, subtrahend] : differences) {
        if (sums.count({std::min(minuend, subtrahend), std::max(minuend, subtrahend)})) minuends.insert(minuend);
        else nears.insert(subtrahend);
    }
    if (nears.size() != 1)
        return fail("frustum planes: expected one of %s's frustum floats (+%s) subtracted from another it is never added to, as the "
                    "projection's far less near, found %zu (%s)",
                    cls.c_str(), Hex(frustumAt).c_str(), nears.size(), List(nears).c_str());
    if (minuends.size() != 2)
        return fail("frustum planes: expected two of %s's frustum floats (+%s) that another is both added to and subtracted from, as "
                    "the projection's right less left and top less bottom, found %zu (%s)",
                    cls.c_str(), Hex(frustumAt).c_str(), minuends.size(), List(minuends).c_str());
    out.nearAt = static_cast<std::uint64_t>(*nears.begin());
    out.rightAt = static_cast<std::uint64_t>(*minuends.begin());
    out.topAt = static_cast<std::uint64_t>(*minuends.rbegin());
    return true;
}

namespace {

// The counted members `cls`'s virtuals release, and the members they store
// the pointer they are handed in rdx into.
bool CameraMembers(const Image& img, const Analysis& an, const std::string& cls, std::set<std::int64_t>& released,
                   std::set<std::int64_t>& set, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    // Starfield's destructor releases its members in a function it hands the
    // camera to, so the functions the virtuals call with the camera in rcx are
    // read as well.
    std::set<std::uint32_t> fns;
    for (const std::uint32_t v : Virtuals(img, vtable)) {
        fns.insert(v);
        Regs regs = Regs::Entry();
        for (const Insn& in : an.Body(v)) {
            if (in.map == 0 && in.opcode == 0xE8 && in.relative && regs.off[kRcx] && *regs.off[kRcx] == 0 && img.Text().Contains(in.target))
                fns.insert(static_cast<std::uint32_t>(in.target));
            regs.Step(in);
        }
    }
    for (const std::uint32_t v : fns) {
        Regs regs = Regs::Entry();
        std::array<std::optional<std::int64_t>, 16> member{};  // the member of the object a register was loaded from
        std::array<bool, 16> handed{};
        std::array<bool, 16> minusOne{};
        handed[kRdx] = true;
        for (const Insn& in : an.Body(v)) {
            const bool self = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base] &&
                              *regs.off[in.base] == 0 && in.disp > 0;
            const bool held = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && member[in.base];
            // dec dword [r+n], or xadd dword [r+n], r32 with -1 in r32: an add
            // of +1 is a reference taken, not one released.
            const bool release = !in.rex_w && ((in.map == 0 && in.opcode == 0xFF && (in.reg & 7) == 1) ||
                                               (in.map == 1 && in.opcode2 == 0xC1 && minusOne[in.reg]));
            if (held && release) released.insert(*member[in.base]);
            if (self && in.map == 0 && in.opcode == 0x89 && in.rex_w && handed[in.reg]) set.insert(in.disp);
            const std::optional<std::int64_t> loaded =
                self && in.map == 0 && in.opcode == 0x8B && in.rex_w ? std::optional<std::int64_t>(in.disp) : std::nullopt;
            const int to = insn::RegRegDst(in);
            const bool copy = to != Insn::kNone && in.rex_w && handed[in.opcode == 0x8B ? in.rm : in.reg];
            const bool copyMinus = to != Insn::kNone && minusOne[in.opcode == 0x8B ? in.rm : in.reg];
            // mov r32, -1, or or r32, -1
            int minus = Insn::kNone;
            if (in.map == 0 && in.opcode >= 0xB8 && in.opcode <= 0xBF && !in.rex_w && (in.imm == -1 || in.imm == 0xFFFFFFFF))
                minus = (in.opcode & 7) + (in.rex_b ? 8 : 0);
            if (in.map == 0 && in.opcode == 0x83 && in.has_modrm && in.mod == 3 && (in.reg & 7) == 1 && in.imm == -1) minus = in.rm;
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) {
                    member[r].reset();
                    handed[r] = false;
                    minusOne[r] = false;
                }
            if (copy) handed[to] = true;
            if (copyMinus) minusOne[to] = true;
            if (minus != Insn::kNone) minusOne[minus] = true;
            if (loaded) member[in.reg] = loaded;
            regs.Step(in);
        }
    }
    return true;
}

}  // namespace

bool FindCameraState(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail) {
    std::set<std::int64_t> released, set;
    if (!CameraMembers(img, an, cls, released, set, fail)) return false;
    std::set<std::int64_t> states;
    for (const std::int64_t m : released)
        if (!set.count(m)) states.insert(m);
    if (states.size() != 1)
        return fail("camera state: expected one counted member %s's virtuals release that none of them sets from what it is handed, "
                    "found %zu (%s; released %s, set %s)",
                    cls.c_str(), states.size(), List(states).c_str(), List(released).c_str(), List(set).c_str());
    at = static_cast<std::uint64_t>(*states.begin());
    return true;
}

bool FindCameraRoot(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail) {
    std::set<std::int64_t> released, set;
    if (!CameraMembers(img, an, cls, released, set, fail)) return false;
    if (set.size() != 1 || !released.count(*set.begin()))
        return fail("camera root: expected one counted member %s's virtuals store the pointer they are handed into, found %zu "
                    "(set %s, released %s)",
                    cls.c_str(), set.size(), List(set).c_str(), List(released).c_str());
    at = static_cast<std::uint64_t>(*set.begin());
    return true;
}

bool FindCameraUpdate(const Image& img, const std::string& base, const std::string& cls, int& slot, Fail& fail) {
    std::uint32_t baseVtable = 0, ownVtable = 0;
    if (!FindVtable(img, MangledClass(base), baseVtable, fail) ||
        !FindVtable(img, MangledClass(cls), ownVtable, fail))
        return false;
    // `cls`'s slots are read as they stand, not as Virtuals reads them, which
    // stops at the first slot another mod has pointed out of the module.
    const std::vector<std::uint32_t> theirs = Virtuals(img, baseVtable);
    std::vector<int> kept;
    for (std::size_t s = 0; s < theirs.size() && img.Rdata().Contains(ownVtable + static_cast<std::uint32_t>(s) * 8, 8); ++s) {
        std::uint64_t q = 0;
        std::memcpy(&q, img.At(ownVtable + static_cast<std::uint32_t>(s) * 8), 8);
        if (q == img.PointerBase() + theirs[s]) kept.push_back(static_cast<int>(s));
    }
    if (kept.size() != 1) {
        std::string list;
        for (const int s : kept) list += (list.empty() ? "" : ", ") + std::to_string(s);
        return fail("camera update: expected one of %s's %zu virtuals that %s keeps as its own, found %zu (%s)", base.c_str(), theirs.size(),
                    cls.c_str(), kept.size(), list.c_str());
    }
    slot = kept.front();
    return true;
}

}  // namespace uht::creation::code
