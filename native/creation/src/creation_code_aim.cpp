// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace uht::creation::code {
namespace {

// The projection the auto-aim solver picks its actor with: what the solver
// calls exactly twice with the same register in rcx, the bound, near and far
// by address in rdx, r8 and r9, and a float tolerance on the stack.
bool Projection(const Analysis& an, std::uint32_t solver, std::uint32_t& out, Fail& fail) {
    const Insns& body = an.Function(solver);
    std::map<std::uint32_t, std::vector<CallSite>> byTarget;
    for (const auto& [k, site] : Calls(body))
        if (insn::IsCall(body[k])) byTarget[body[k].target].push_back(site);
    std::set<std::uint32_t> found;
    for (const auto& [target, sites] : byTarget) {
        if (sites.size() != 2) continue;
        int rcxFrom = Insn::kNone;
        bool fits = true;
        for (const CallSite& s : sites) {
            const Insn* c = s.writer[kRcx];
            const int from = c && c->opcode == 0x8B && c->rex_w && c->mod == 3 ? c->rm : Insn::kNone;
            if (from == Insn::kNone || (rcxFrom != Insn::kNone && from != rcxFrom)) fits = false;
            rcxFrom = from;
            for (int r : {kRdx, kR8, kR9}) {
                const Insn* w = s.writer[r];
                if (!w || w->opcode != 0x8D || !w->rex_w || w->index != Insn::kNone || (w->base != kRsp && w->base != kRbp))
                    fits = false;
            }
            const auto tol = s.stack.find(0x20);
            if (tol == s.stack.end() || !IsFloatStore(*tol->second)) fits = false;
        }
        if (fits) found.insert(target);
    }
    if (found.size() != 1)
        return fail("projection: expected one function the auto-aim solver calls twice on one object, found %zu (%s)", found.size(),
                    List(found).c_str());
    out = *found.begin();
    return true;
}

// A projectile launch's shape: the first field it reads from its data as a
// pointer and tests for null straight after (the actor firing), and the one
// pair of adjacent floats of its data it passes on by address in rdx and r8
// and stores into (the shot's yaw and pitch).
bool LaunchShape(const Insns& launch, Fire& out) {
    {
        Regs regs = Regs::Entry();
        for (std::size_t k = 0; k + 1 < launch.size() && !out.shooterAt; ++k) {
            const Insn& in = launch[k];
            const Insn& next = launch[k + 1];
            if (in.opcode == 0x8B && in.rex_w && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base] &&
                *regs.off[in.base] == 0 && in.disp > 0 && next.opcode == 0x85 && next.rex_w && next.mod == 3 &&
                next.reg == in.reg && next.rm == in.reg)
                out.shooterAt = static_cast<std::uint64_t>(in.disp);
            regs.Step(in);
        }
    }
    if (!out.shooterAt) return false;

    std::set<std::pair<std::int64_t, std::int64_t>> angles;
    std::set<std::int64_t> floatStores;
    Regs regs = Regs::Entry();
    std::optional<std::int64_t> rdx, r8;
    for (const Insn& in : launch) {
        const auto field = [&](const Insn& x) -> std::optional<std::int64_t> {
            if (x.index != Insn::kNone || x.base < 0 || x.base >= 16 || !regs.off[x.base]) return std::nullopt;
            return *regs.off[x.base] + x.disp;
        };
        if (IsFloatStore(in))
            if (const auto f = field(in)) floatStores.insert(*f);
        if (in.opcode == 0x8D && in.rex_w && in.HasMemory() && (in.reg == kRdx || in.reg == kR8)) {
            (in.reg == kRdx ? rdx : r8) = field(in);
        } else if (insn::IsCall(in)) {
            if (rdx && r8 && *r8 == *rdx + 4) angles.insert({*rdx, *r8});
            rdx.reset();
            r8.reset();
        } else {
            if (insn::Clobbers(in, kRdx)) rdx.reset();
            if (insn::Clobbers(in, kR8)) r8.reset();
        }
        regs.Step(in);
    }
    if (angles.size() != 1) return false;
    const auto [yaw, pitch] = *angles.begin();
    if (!floatStores.count(yaw) || !floatStores.count(pitch)) return false;
    out.yawAt = static_cast<std::uint64_t>(yaw);
    out.pitchAt = static_cast<std::uint64_t>(pitch);
    return true;
}

}  // namespace

bool FindFire(const Image& img, const Analysis& an, const std::vector<std::string>& autoAimReads, Fire& out, Fail& fail) {
    if (!SettingReader(img, an, autoAimReads, out.autoAim, fail)) return false;
    const Insns& solver = an.Function(out.autoAim);

    // The point the solver caches: three float stores at P, P+4 and P+8 of the
    // actor it was handed.
    std::set<std::int64_t> stored;
    {
        Regs regs = Regs::Entry();
        for (const Insn& in : solver) {
            if (IsFloatStore(in) && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base] &&
                *regs.off[in.base] == 0)
                stored.insert(in.disp);
            regs.Step(in);
        }
    }
    std::set<std::int64_t> points;
    for (const std::int64_t d : stored)
        if (d > 0 && stored.count(d + 4) && stored.count(d + 8)) points.insert(d);
    if (points.size() != 1) return fail("fire: expected one float triple the auto-aim solver stores in its actor, found %zu", points.size());
    const std::int64_t point = *points.begin();

    std::uint32_t singleton = 0;
    if (!Singleton(img, an, "PlayerCamera", singleton, fail)) return false;

    std::set<std::uint32_t> launches;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(singleton)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn || fn == out.autoAim || launches.count(fn)) continue;
        int seen = 0;
        for (const Insn& in : an.Function(fn))
            if (IsFloatLoad(in) && in.index == Insn::kNone && in.base != Insn::kRip && in.disp >= point && in.disp <= point + 8 &&
                (in.disp - point) % 4 == 0)
                seen |= 1 << ((in.disp - point) / 4);
        if (seen == 7) launches.insert(fn);
    }

    // Of those, the launch reads the actor firing from its data and passes the
    // shot's yaw and pitch on by address.
    std::vector<Fire> shaped;
    for (std::uint32_t fn : launches) {
        Fire f;
        f.launch = fn;
        if (LaunchShape(an.Function(fn), f)) shaped.push_back(f);
    }
    if (shaped.size() != 1)
        return fail("fire: expected one launch among the %zu functions reading the solver's point at +%s and the PlayerCamera "
                    "singleton (%s), found %zu",
                    launches.size(), Hex(point).c_str(), List(launches).c_str(), shaped.size());
    out.launch = shaped[0].launch;
    out.shooterAt = shaped[0].shooterAt;
    out.yawAt = shaped[0].yawAt;
    out.pitchAt = shaped[0].pitchAt;

    return Projection(an, out.autoAim, out.boundToScreen, fail);
}

bool FindAimProjection(const Image& img, const Analysis& an, const std::vector<std::string>& autoAimReads, std::uint32_t& out,
                       Fail& fail) {
    std::uint32_t solver = 0;
    return SettingReader(img, an, autoAimReads, solver, fail) && Projection(an, solver, out, fail);
}

}  // namespace uht::creation::code
