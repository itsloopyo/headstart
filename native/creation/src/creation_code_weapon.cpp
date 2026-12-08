// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace uht::creation::code {

namespace {

// The writable globals `body` loads a register from.
std::set<std::uint32_t> LoadedGlobals(const Image& img, const Insns& body) {
    std::set<std::uint32_t> out;
    for (const Insn& in : body)
        if (insn::IsMovRegFromMem(in, in.reg) && in.IsRipRelative() && img.Data().Contains(in.RipTarget(), 8)) out.insert(in.RipTarget());
    return out;
}

// mov byte ptr [rsp + 0x30], imm8: the seventh argument of the call after it.
bool PassByte(const Insn* in, std::int64_t& pass) {
    if (!in || in->map != 0 || in->opcode != 0xC6 || (in->reg & 7) != 0 || !in->has_imm || !in->IsMem(kRsp) || in->disp != 0x30)
        return false;
    pass = in->imm;
    return true;
}

// What the pass builder `body` reads of the camera it is handed in r8: the
// offsets of its qword and dword loads, of its 16-byte row loads (movups,
// movaps), and of anything else it reads there. Empty, with `why`, when it
// hands the camera on (stores it, takes an address in it, leaves it in an
// argument register at a call or a jump out of the function, or reads it with
// a string instruction), since then what it reads is not all there is.
struct CameraReads {
    std::set<std::int64_t> qwords, dwords, rows, other;
};
bool ReadsOfCamera(const Insns& body, CameraReads& out, std::string& why) {
    std::array<bool, 16> camera{};
    camera[kR8] = true;
    const std::uint32_t first = body.empty() ? 0 : body.front().rva, last = body.empty() ? 0 : body.back().rva;
    for (const Insn& in : body) {
        // movs and cmps read rsi (6) and rdi (7), lods rsi, stos and scas rdi. A8 and
        // A9 among them are test al/eax, imm.
        const bool movsCmps = in.map == 0 && in.opcode >= 0xA4 && in.opcode <= 0xA7;
        const bool lods = in.map == 0 && (in.opcode == 0xAC || in.opcode == 0xAD);
        const bool stosScas = in.map == 0 && (in.opcode == 0xAA || in.opcode == 0xAB || in.opcode == 0xAE || in.opcode == 0xAF);
        if (((movsCmps || lods) && camera[6]) || ((movsCmps || stosScas) && camera[7])) {
            why = "reads the camera with the string instruction at " + Hex(in.rva);
            return false;
        }
        // A jump at the entry is another mod's hook, whose detour comes back
        // to these instructions with the same arguments.
        const bool leaves = EndsBlock(in) && in.rva != first && in.opcode != 0xC3 && in.opcode != 0xC2 &&
                            (!in.relative || in.target < first || in.target > last);
        const bool off = in.HasMemory() && in.base >= 0 && in.base < 16 && camera[in.base];
        if (off && (in.index != Insn::kNone || (in.map == 0 && in.opcode == 0x8D))) {
            why = "takes an address in the camera at " + Hex(in.rva);
            return false;
        }
        if (in.map == 0 && in.opcode == 0x89 && in.rex_w && in.HasMemory() && camera[in.reg]) {
            why = "stores the camera at " + Hex(in.rva);
            return false;
        }
        if (insn::IsCall(in) || IsIndirectCall(in) || leaves) {
            for (const int reg : {kRcx, kRdx, kR8, kR9})
                if (camera[reg]) {
                    why = "hands the camera to the call or jump at " + Hex(in.rva);
                    return false;
                }
        }
        if (off) {
            const bool gpr = in.map == 0 && in.opcode == 0x8B && !in.opsize16;
            const bool scalar = in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF2;
            const bool row = in.map == 1 && (in.opcode2 == 0x10 || in.opcode2 == 0x28) && in.rep == 0 && !in.opsize16 && !in.vex66;
            if ((gpr && in.rex_w) || scalar) out.qwords.insert(in.disp);
            else if (gpr) out.dwords.insert(in.disp);
            else if (row) out.rows.insert(in.disp);
            else out.other.insert(in.disp);
        }
        const int copy = insn::RegRegDst(in);
        const bool copied = copy != Insn::kNone && in.rex_w && camera[in.opcode == 0x8B ? in.rm : in.reg];
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) camera[r] = false;
        if (copied) camera[copy] = true;
    }
    return true;
}

}  // namespace

bool FindWeaponPass(const Image& img, const Analysis& an, const std::string& sceneClass, const std::string& cameraClass, WeaponPass& out,
                    Fail& fail) {
    std::uint32_t sceneVtable = 0, cameraVtable = 0;
    if (!FindVtable(img, MangledClass(sceneClass), sceneVtable, fail) ||
        !FindVtable(img, MangledClass(cameraClass), cameraVtable, fail))
        return false;
    // What each scene virtual calls directly.
    std::map<std::uint32_t, std::set<std::uint32_t>> callersOf;
    for (const std::uint32_t fn : Virtuals(img, sceneVtable))
        for (const Insn& in : an.Body(fn))
            if (insn::IsCall(in)) callersOf[in.target].insert(fn);
    std::set<std::uint32_t> builds;
    for (const auto& [target, scene] : callersOf) {
        std::set<std::uint32_t> walked;
        for (const cameraunlock::memory::x64::Ref& r : an.RelTo(target)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn || !walked.insert(fn).second) continue;
            const Insns& body = an.Function(fn);
            std::set<std::int64_t> passes;
            for (const auto& [k, site] : Calls(body)) {
                std::int64_t pass = 0;
                const auto stored = site.stack.find(0x30);
                if (body[k].opcode == 0xE8 && body[k].target == target && stored != site.stack.end() && PassByte(stored->second, pass))
                    passes.insert(pass);
            }
            if (passes.count(0) && passes.count(1) && passes.count(2)) builds.insert(target);
        }
    }
    if (builds.size() != 1)
        return fail("weapon pass: expected one function a %s virtual calls that another calls for passes 0, 1 and 2, found %zu (%s)",
                    sceneClass.c_str(), builds.size(), List(builds).c_str());
    const std::uint32_t build = *builds.begin();
    std::set<std::uint32_t> registry;
    for (const std::uint32_t fn : callersOf[build]) {
        const std::set<std::uint32_t> g = LoadedGlobals(img, an.Body(fn));
        registry.insert(g.begin(), g.end());
    }
    const std::vector<std::uint32_t> virtuals = Virtuals(img, cameraVtable);
    std::vector<int> slots;
    for (std::size_t s = 0; s < virtuals.size(); ++s) {
        const std::set<std::uint32_t> g = LoadedGlobals(img, an.Body(virtuals[s]));
        if (std::any_of(g.begin(), g.end(), [&](std::uint32_t at) { return registry.count(at) != 0; })) slots.push_back(static_cast<int>(s));
    }
    if (slots.size() != 1) {
        std::string list;
        for (const int s : slots) list += (list.empty() ? "" : ", ") + std::to_string(s);
        return fail("weapon pass: expected one %s virtual loading a global the %s virtual calling the builder loads, found %zu (%s)",
                    cameraClass.c_str(), sceneClass.c_str(), slots.size(), list.c_str());
    }
    CameraReads reads;
    std::string why;
    if (!ReadsOfCamera(an.Function(build), reads, why)) return fail("weapon pass: the builder at 0x%X %s", build, why.c_str());
    std::set<std::int64_t> eyes;
    for (const std::int64_t q : reads.qwords)
        if (reads.dwords.count(q + 8)) eyes.insert(q);
    if (eyes.size() != 1)
        return fail("weapon pass: expected the builder at 0x%X to read the camera's eye as one qword and the dword after it, found %zu (%s)",
                    build, eyes.size(), List(eyes).c_str());
    const std::int64_t eye = *eyes.begin();
    const std::int64_t view = reads.rows.empty() ? 0 : *reads.rows.begin();
    if (reads.rows != std::set<std::int64_t>{view, view + 0x10, view + 0x20, view + 0x30})
        return fail("weapon pass: expected the builder at 0x%X to read the camera's view as four rows of 16 bytes, found rows at (%s)", build,
                    List(reads.rows).c_str());
    const std::int64_t extent = view + 0x40;
    std::set<std::int64_t> all = reads.other;
    all.insert(reads.qwords.begin(), reads.qwords.end());
    all.insert(reads.dwords.begin(), reads.dwords.end());
    if (eye < 0 || view < 0 || (eye + 12 > view && eye < extent) || *all.rbegin() >= extent || *all.begin() < 0)
        return fail("weapon pass: the builder at 0x%X reads the camera's eye at 0x%llX and its view at 0x%llX, and also reads (%s)", build,
                    static_cast<unsigned long long>(eye), static_cast<unsigned long long>(view), List(all).c_str());
    out = {build, virtuals[static_cast<std::size_t>(slots.front())], slots.front(), eye, view, extent};
    return true;
}

namespace {

// je or jne, short or near.
bool IsEqualBranch(const Insn& in) {
    return in.relative && ((in.map == 0 && (in.opcode == 0x74 || in.opcode == 0x75)) ||
                           (in.map == 1 && (in.opcode2 == 0x84 || in.opcode2 == 0x85)));
}

// cmp byte ptr [reg + disp], r8 or imm8.
bool IsByteCompare(const Insn& in) {
    return in.map == 0 && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
           (in.opcode == 0x38 || (in.opcode == 0x80 && (in.reg & 7) == 7));
}

// The node update in `body`: call [reg + disp] handed in rdx the address of a
// struct one of whose dwords was just stored from a writable global.
struct NodeUpdate {
    int slot = 0;
    std::uint32_t flags = 0;
    std::int64_t flagsAt = 0;
};
std::vector<NodeUpdate> NodeUpdates(const Image& img, const Insns& body) {
    std::vector<NodeUpdate> out;
    std::array<std::uint32_t, 16> loaded{};
    std::array<std::optional<std::pair<int, std::int64_t>>, 16> address{};
    std::map<std::pair<int, std::int64_t>, std::uint32_t> stored;
    for (const Insn& in : body) {
        if (IsIndirectCall(in) && in.HasMemory() && in.base >= 0 && in.base < 16 && in.index == Insn::kNone && in.disp % 8 == 0 &&
            address[kRdx]) {
            const auto [base, at] = *address[kRdx];
            for (const auto& [where, global] : stored)
                if (where.first == base && where.second > at && where.second - at < 0x100)
                    out.push_back({static_cast<int>(in.disp / 8), global, where.second - at});
        }
        if (in.map == 0 && in.opcode == 0x89 && !in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
            loaded[in.reg])
            stored[{in.base, in.disp}] = loaded[in.reg];
        std::uint32_t global = 0;
        if (in.map == 0 && in.opcode == 0x8B && !in.rex_w && !in.opsize16 && in.IsRipRelative() && img.Data().Contains(in.RipTarget(), 4))
            global = in.RipTarget();
        const bool lea = in.opcode == 0x8D && in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16;
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) {
                loaded[r] = 0;
                address[r].reset();
            }
        if (global) loaded[in.reg] = global;
        if (lea) address[in.reg] = std::make_pair(in.base, in.disp);
        if (insn::IsCall(in) || IsIndirectCall(in)) stored.clear();
    }
    return out;
}

// Which members of the entry the beam update hands the conversion at `convert`
// the module's point from and puts the converted point into: the stack point
// handed in rdx is stored from a vector loaded at `fromAt` of the node one
// member of the entry holds (the module's world translation), and, after the
// call, a vector loaded from that point is stored at `toAt` of the node
// another member holds (the beam's local translation).
void BeamMembers(const Insns& body, std::uint32_t convert, std::int64_t fromAt, std::int64_t toAt, std::set<std::int64_t>& modules,
                 std::set<std::int64_t>& beams) {
    Regs regs = Regs::Entry();
    std::array<std::optional<std::int64_t>, 16> held{};  // the member of the entry a register was loaded from
    // What a vector register holds: a slot of a node an entry member holds
    // (member, offset), or a stack slot (base register, offset).
    struct Vector {
        bool node = false;
        std::int64_t a = 0, b = 0;
    };
    std::array<std::optional<Vector>, 16> xmm{};
    std::map<std::pair<int, std::int64_t>, std::pair<std::int64_t, std::int64_t>> stack;  // stack slot -> node slot stored there
    // The stack slot last lea'd into rdx, and the one the conversion was handed.
    std::optional<std::pair<int, std::int64_t>> point, converted;
    for (const Insn& in : body) {
        const bool plain = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16;
        if (in.map == 1 && in.has_modrm) {
            const int x = in.reg & 15;
            const bool load = in.opcode2 == 0x10 || in.opcode2 == 0x28 || in.opcode2 == 0x6F;
            const bool store = in.opcode2 == 0x11 || in.opcode2 == 0x29 || in.opcode2 == 0x7F;
            if ((load || store) && in.mod == 3) {
                // A whole-register copy carries what it holds; a scalar move
                // between registers merges lanes, so the destination is unknown.
                const int to = load ? x : in.rm & 15, from = load ? in.rm & 15 : x;
                if (in.rep == 0) xmm[to] = xmm[from];
                else xmm[to].reset();
            } else if (load && plain) {
                if (held[in.base]) xmm[x] = Vector{true, *held[in.base], in.disp};
                else if (Nonvolatile(in.base) || in.base == kRsp) xmm[x] = Vector{false, in.base, in.disp};
                else xmm[x].reset();
            } else if (store && plain && xmm[x]) {
                if (!xmm[x]->node && held[in.base] && in.disp == toAt && converted && xmm[x]->a == converted->first &&
                    xmm[x]->b == converted->second)
                    beams.insert(*held[in.base]);
                if (xmm[x]->node && !held[in.base] && (Nonvolatile(in.base) || in.base == kRsp))
                    stack[{in.base, in.disp}] = {xmm[x]->a, xmm[x]->b};
            } else if (!store && !(in.opcode2 >= 0x2E && in.opcode2 <= 0x2F)) {
                xmm[x].reset();
            }
        } else if (in.map == 2 || in.map == 3) {
            xmm[in.reg & 15].reset();
        }
        if (insn::IsCall(in) || IsIndirectCall(in)) {
            for (auto& v : xmm) v.reset();
        }
        std::optional<std::int64_t> loaded;
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && plain && regs.off[in.base]) loaded = *regs.off[in.base] + in.disp;
        const int to = insn::RegRegDst(in);
        const std::optional<std::int64_t> copied = to != Insn::kNone && in.rex_w ? held[in.opcode == 0x8B ? in.rm : in.reg] : std::nullopt;
        const bool pointLea = in.map == 0 && in.opcode == 0x8D && in.rex_w && plain && in.reg == kRdx && (Nonvolatile(in.base) || in.base == kRsp);
        if (insn::Clobbers(in, kRdx) && !pointLea && !(in.map == 0 && in.opcode == 0xE8)) point.reset();
        if (pointLea) point = std::make_pair(static_cast<int>(in.base), in.disp);
        if (in.map == 0 && in.opcode == 0xE8 && in.relative && in.target == convert && point) {
            converted = point;
            if (const auto it = stack.find(*point); it != stack.end() && it->second.second == fromAt) modules.insert(it->second.first);
        }
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) held[r].reset();
        if (loaded) held[in.reg] = loaded;
        if (to != Insn::kNone && copied) held[to] = copied;
        regs.Step(in);
    }
}

}  // namespace

bool FindLaserBeam(const Image& img, const Analysis& an, const std::string& cameraClass, std::int64_t worldTranslateAt,
                   std::int64_t localTranslateAt, LaserBeam& out, Fail& fail) {
    std::uint32_t camera = 0;
    if (!Singleton(img, an, cameraClass, camera, fail)) return false;
    // Each call handed the singleton in rcx and one stack point in rdx and r8,
    // with the byte of the entry its function compared to branch over it.
    struct Site {
        std::uint32_t fn, target;
        std::optional<std::int64_t> compared;
    };
    std::vector<Site> sites;
    std::set<std::uint32_t> walked, converts;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(camera)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn || !walked.insert(fn).second) continue;
        const Insns& body = an.Function(fn);
        Regs regs = Regs::Entry();
        std::optional<std::int64_t> compared;
        std::uint32_t skipTo = 0;
        const auto calls = Calls(body);
        std::size_t next = 0;
        for (std::size_t k = 0; k < body.size(); ++k) {
            const Insn& in = body[k];
            if (next < calls.size() && calls[next].first == k) {
                const CallSite& site = calls[next++].second;
                const Insn* rcx = site.writer[kRcx];
                const Insn* rdx = site.writer[kRdx];
                const Insn* r8 = site.writer[kR8];
                if (in.opcode == 0xE8 && rcx && insn::IsMovRegFromMem(*rcx, kRcx) && rcx->IsRipRelative() && rcx->RipTarget() == camera &&
                    rdx && r8 && insn::IsLea(*rdx, kRdx) && insn::IsLea(*r8, kR8) && rdx->HasMemory() && rdx->base != Insn::kRip &&
                    rdx->index == Insn::kNone && r8->index == Insn::kNone && rdx->base == r8->base && rdx->disp == r8->disp) {
                    sites.push_back({fn, in.target, skipTo > in.rva ? compared : std::nullopt});
                    converts.insert(in.target);
                }
                compared.reset();
            }
            if (IsByteCompare(in) && regs.off[in.base] && *regs.off[in.base] == 0 && k + 1 < body.size() && IsEqualBranch(body[k + 1])) {
                compared = in.disp;
                skipTo = body[k + 1].target;
            }
            regs.Step(in);
        }
    }
    if (converts.size() != 1)
        return fail("laser beam: expected one function called with the %s singleton and one stack point in both rdx and r8, found %zu (%s)",
                    cameraClass.c_str(), converts.size(), List(converts).c_str());
    // The beam update updates the beam and the node at its far end alike.
    std::vector<std::pair<Site, NodeUpdate>> found;
    for (const Site& site : sites) {
        std::set<std::tuple<int, std::uint32_t, std::int64_t>> kinds;
        for (const NodeUpdate& u : NodeUpdates(img, an.Function(site.fn))) kinds.insert({u.slot, u.flags, u.flagsAt});
        if (kinds.size() == 1 && site.compared) {
            const auto& [slot, flags, flagsAt] = *kinds.begin();
            found.emplace_back(site, NodeUpdate{slot, flags, flagsAt});
        }
    }
    if (found.size() != 1) {
        std::set<std::uint32_t> fns;
        for (const auto& f : found) fns.insert(f.first.fn);
        return fail("laser beam: expected one caller of the conversion at 0x%X that tests a byte of its entry first and updates nodes "
                    "through one virtual, handing it update flags from one global, found %zu (%s)",
                    *converts.begin(), found.size(), List(fns).c_str());
    }
    const auto& [site, update] = found.front();
    std::set<std::int64_t> modules, beams;
    BeamMembers(an.Function(site.fn), site.target, worldTranslateAt, localTranslateAt, modules, beams);
    if (modules.size() != 1 || beams.size() != 1)
        return fail("laser beam: expected the update at 0x%X to hand the conversion the world translation (+0x%llX) of one node its "
                    "entry holds and put the result in the local translation (+0x%llX) of one other, found %zu (%s) and %zu (%s)",
                    site.fn, static_cast<unsigned long long>(worldTranslateAt), static_cast<unsigned long long>(localTranslateAt),
                    modules.size(), List(modules).c_str(), beams.size(), List(beams).c_str());
    out = {site.fn, *site.compared, update.slot, update.flags, update.flagsAt, *beams.begin(), *modules.begin()};
    return true;
}


}  // namespace uht::creation::code
