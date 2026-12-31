// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <compare>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "code_shapes.h"

namespace uht::respawn {
namespace {

using namespace shapes;

// How much of each function is read, in bytes; the int3 padding after a
// function ends a run first.
constexpr std::uint32_t kMethodBytes = 0x2000;  // CViewRender's methods, RenderView's callees, the submitter
constexpr std::uint32_t kUpdaterBytes = 0x400;
constexpr std::uint32_t kBuildRenderViewBytes = 0x800;
constexpr std::uint32_t kRenderViewWalkBytes = 0x8000;
constexpr std::uint32_t kRegistrationBytes = 0x80000;  // a RecvProp table registration
constexpr std::uint32_t kEngineMethodBytes = 0x100;
constexpr std::uint32_t kPauseTailBytes = 0x20;
constexpr std::uint32_t kGetterBytes = 0x20;
constexpr std::uint32_t kWorldToScreenBytes = 0x200;
constexpr std::uint32_t kTraceWrapperBytes = 0x100;
constexpr std::uint32_t kTraceLineBytes = 0x100;
constexpr std::uint32_t kSoundControllerBytes = 0x100;  // up to where a sound controller is named
constexpr std::size_t kViewRenderSlots = 64;
constexpr std::size_t kEngineClientSlots = 600;

// How many instructions after the one that loads an argument the call it is
// handed to may come.
constexpr std::size_t kArgumentReach = 4;
// How many instructions after a RUI instance is allocated the call it is
// handed to may come.
constexpr std::size_t kInstanceReach = 39;
// IsPaused opens with the call that fetches the client state, among its first
// three instructions, and jumps on within three more.
constexpr std::size_t kClientStateCallBy = 3;
constexpr std::size_t kTailJumpReach = 3;
constexpr std::uint32_t kVectorBytes = 3 * sizeof(float);

struct RenderShape {
    Va function = 0;
    std::uint32_t mainView = 0;
    std::uint32_t slot = 0;  // byte offset of the vcall
};

// Render: three calls to one function, each handed a different render view of
// `this` in rcx, and a virtual call handed one of those views in rdx.
std::optional<RenderShape> AsRender(const Image& client, Va method) {
    const std::vector<Insn> code = Linear(client, method, kMethodBytes);
    std::map<Va, std::set<std::uint32_t>> preps;
    std::map<Va, int> base;
    for (std::size_t k = 1; k < code.size(); ++k) {
        if (!DirectCall(code[k]) || !LeaOff(code[k - 1], kRcx)) continue;
        const Va t = Target(code[k]);
        if (base.count(t) && base[t] != code[k - 1].base) continue;
        base[t] = code[k - 1].base;
        preps[t].insert(static_cast<std::uint32_t>(code[k - 1].disp));
    }
    std::optional<RenderShape> found;
    for (const auto& [prep, views] : preps) {
        if (views.size() < 3) continue;
        const int viewsBase = base.at(prep);
        std::optional<std::uint32_t> handed;
        for (const Insn& i : code) {
            if (LeaOff(i, kRdx) && i.base == viewsBase && views.count(static_cast<std::uint32_t>(i.disp)))
                handed = static_cast<std::uint32_t>(i.disp);
            else if (DirectCall(i)) handed.reset();
            else if (IndirectCall(i) && i.Memory() && i.base != Insn::kRip && handed && i.disp >= 0) {
                if (found) return std::nullopt;
                found = RenderShape{method, *handed, static_cast<std::uint32_t>(i.disp)};
                handed.reset();
            }
        }
    }
    return found;
}

// The one CViewRender method shaped like Render.
RenderShape FindRenderMethod(const Image& client, const std::vector<Va>& methods) {
    std::optional<RenderShape> render;
    for (Va m : methods) {
        if (const auto found = AsRender(client, m)) {
            if (render && render->function != found->function)
                throw std::runtime_error("CViewRender has two methods shaped like Render, at " + Rva(client, render->function) + " and " +
                                         Rva(client, found->function));
            render = found;
        }
    }
    if (!render)
        throw std::runtime_error("no CViewRender method preps three render views through one call and hands one of them to a virtual call");
    return *render;
}

// The updater: the callee of Render that hands the main view in rdx to a
// call, which is BuildRenderView.
void FindUpdater(const Image& client, RenderFound& r) {
    std::set<std::pair<Va, Va>> builds;
    std::set<Va> returns, read;
    for (const Insn& c : Linear(client, r.render, kMethodBytes)) {
        if (!DirectCall(c)) continue;
        const Va callee = Target(c);
        if (!client.InCode(callee) || !read.insert(callee).second) continue;
        const std::vector<Insn> code = Linear(client, callee, kUpdaterBytes);
        for (std::size_t k = 0; k + 1 < code.size(); ++k) {
            if (!LeaOff(code[k], kRdx) || static_cast<std::uint32_t>(code[k].disp) != r.mainView) continue;
            if (const auto n = FirstCallIsDirect(code, k + 1, k + 1 + kArgumentReach)) {
                builds.insert({callee, Target(code[*n])});
                returns.insert(code[*n].next);
            }
        }
    }
    if (builds.size() != 1)
        throw std::runtime_error(std::to_string(builds.size()) + " of Render's callees build the main view (+" + Hex(r.mainView) +
                                 ") through a call, not one");
    if (returns.size() != 1)
        throw std::runtime_error("the updater at " + Rva(client, builds.begin()->first) + " builds the main view from " +
                                 std::to_string(returns.size()) + " call sites, not one");
    r.updater = builds.begin()->first;
    r.buildRenderView = builds.begin()->second;
    r.mainBuildReturn = *returns.begin();
}

// Carries the registers that hold the setup and the out argument across a
// register copy, and drops one an instruction overwrites.
void FollowRegisters(const Insn& i, std::set<int>& setup, std::set<int>& out) {
    if (const auto c = Copy(i)) {
        const bool s = setup.count(c->second) != 0, o = out.count(c->second) != 0;
        setup.erase(c->first), out.erase(c->first);
        if (s) setup.insert(c->first);
        if (o) out.insert(c->first);
    } else if (const int w = Written(i); w >= 0) {
        setup.erase(w), out.erase(w);
    }
}

// The setup fields BuildRenderView reads, from the run of its code.
void ReadSetup(const Image& client, RenderFound& r) {
    const std::vector<Insn> code = Linear(client, r.buildRenderView, kBuildRenderViewBytes);
    std::set<int> setup{kRcx}, out{kRdx};
    std::optional<std::uint32_t> origin, angles;
    std::optional<std::uint32_t> pendingOrigin, pendingAngles;
    std::map<int, std::uint32_t> xmmFromSetup;
    std::map<std::uint32_t, std::uint32_t> outFromSetup;
    std::map<int, std::uint32_t> regFromSetup;
    std::set<std::uint32_t> tans, nears;
    for (std::size_t k = 0; k < code.size(); ++k) {
        const Insn& i = code[k];
        if (LeaOff(i, kRdx) && setup.count(i.base)) pendingOrigin = static_cast<std::uint32_t>(i.disp);
        if (LeaOff(i, kR8) && setup.count(i.base)) pendingAngles = static_cast<std::uint32_t>(i.disp);
        if (XmmLoad(i) && setup.count(i.base) && i.disp >= 0) xmmFromSetup[i.reg] = static_cast<std::uint32_t>(i.disp);
        else if (XmmLoad(i)) xmmFromSetup.erase(i.reg);
        // The run reads both branches as one, so a store's base may be the out
        // argument still in rdx; the load that hands the tangent on is checked
        // against the copy of it kept across calls.
        if (XmmStore(i) && PlainBase(i) && xmmFromSetup.count(i.reg) && i.disp >= 0)
            outFromSetup[static_cast<std::uint32_t>(i.disp)] = xmmFromSetup[i.reg];
        if (Store32(i) && PlainBase(i) && regFromSetup.count(i.reg) && i.disp >= 0)
            outFromSetup[static_cast<std::uint32_t>(i.disp)] = regFromSetup[i.reg];
        if (Load32(i) && setup.count(i.base) && i.disp >= 0) regFromSetup[i.reg] = static_cast<std::uint32_t>(i.disp);
        else if (const int w = Written(i); w >= 0) regFromSetup.erase(w);
        // The projection is built from tan(fovX/2) as its first float argument and the near plane as its third.
        if (XmmLoad(i) && i.reg == 1 && out.count(i.base) && outFromSetup.count(static_cast<std::uint32_t>(i.disp)) &&
            FirstCallIsDirect(code, k + 1, code.size()))
            tans.insert(outFromSetup[static_cast<std::uint32_t>(i.disp)]);
        if (XmmLoad(i) && i.reg == 3 && out.count(i.base) && outFromSetup.count(static_cast<std::uint32_t>(i.disp)) &&
            FirstCallIsDirect(code, k + 1, code.size()))
            nears.insert(outFromSetup[static_cast<std::uint32_t>(i.disp)]);
        if (Call(i)) {
            if (DirectCall(i) && pendingOrigin && pendingAngles) {
                if ((origin && *origin != *pendingOrigin) || (angles && *angles != *pendingAngles))
                    throw std::runtime_error("BuildRenderView at " + Rva(client, r.buildRenderView) +
                                             " hands its view builder two different setup origins or angles");
                origin = pendingOrigin;
                angles = pendingAngles;
            }
            pendingOrigin.reset();
            pendingAngles.reset();
            for (int v : kCallClobbered) setup.erase(v), out.erase(v);
            xmmFromSetup.clear();
            regFromSetup.clear();
            continue;
        }
        FollowRegisters(i, setup, out);
    }
    if (!origin || !angles)
        throw std::runtime_error("BuildRenderView at " + Rva(client, r.buildRenderView) +
                                 " hands no call the setup's origin in rdx and angles in r8");
    if (tans.size() != 1)
        throw std::runtime_error("BuildRenderView at " + Rva(client, r.buildRenderView) + " builds its projection from " +
                                 std::to_string(tans.size()) + " setup fields, not one tangent");
    if (nears.size() != 1)
        throw std::runtime_error("BuildRenderView at " + Rva(client, r.buildRenderView) + " builds its projection from " +
                                 std::to_string(nears.size()) + " setup fields, not one near plane");
    r.origin = *origin;
    r.angles = *angles;
    r.tanFov = *tans.begin();
    r.nearPlane = *nears.begin();
}

// A callee of RenderView that makes a RUI instance and hands it to a filler,
// with the instance fields it stores between.
struct InstanceMaker {
    Va submitter = 0;
    Va filler = 0;
    std::uint32_t transform = 0;
    std::uint32_t size = 0;
    auto operator<=>(const InstanceMaker&) const = default;
};

// A RUI instance made: the block stored into it, its size, then a direct call
// handed it.
std::set<InstanceMaker> InstanceMakers(const Image& client, Va renderView) {
    const source::Walk walk = source::WalkFunction(client, renderView, kRenderViewWalkBytes);
    std::set<InstanceMaker> makers;
    for (Va callee : walk.calls) {
        if (!client.InCode(callee)) continue;
        const std::vector<Insn> code = Linear(client, callee, kMethodBytes);
        for (std::size_t k = 0; k < code.size(); ++k) {
            if (!IndirectCall(code[k]) || !code[k].RipRelative()) continue;
            std::optional<std::uint32_t> transform, size;
            for (std::size_t n = k + 1; n < code.size() && n <= k + kInstanceReach; ++n) {
                const Insn& i = code[n];
                if (Call(i)) {
                    if (DirectCall(i) && transform && size) makers.insert({callee, Target(i), *transform, *size});
                    break;
                }
                if (!transform && StoreQword(i) && i.base == kRax && i.index == Insn::kNone && i.disp > 0)
                    transform = static_cast<std::uint32_t>(i.disp);
                if (!size && StoreTwoFloats(i) && i.base == kRax && i.disp >= 0) size = static_cast<std::uint32_t>(i.disp);
            }
        }
    }
    return makers;
}

// The block: allocated, kept in a register that is later stored into an
// instance's transform field, its first 16-byte record written before the
// next call.
std::uint32_t BlockOrigin(const Image& client, const CrosshairFound& c) {
    const std::vector<Insn> code = Linear(client, c.submitter, kMethodBytes);
    std::set<std::uint32_t> origins;
    for (std::size_t k = 0; k + 1 < code.size(); ++k) {
        if (!IndirectCall(code[k]) || !code[k].RipRelative()) continue;
        const auto kept = Copy(code[k + 1]);
        if (!kept || kept->second != kRax) continue;
        const int block = kept->first;
        bool stored = false;
        for (std::size_t n = k + 2; n < code.size() && !stored; ++n)
            stored = StoreQword(code[n]) && code[n].reg == block && static_cast<std::uint32_t>(code[n].disp) == c.transform;
        if (!stored) continue;
        for (std::size_t n = k + 2; n < code.size() && !Call(code[n]); ++n) {
            if (XmmStore(code[n]) && (code[n].base == kRax || code[n].base == block) && code[n].disp >= 0) {
                origins.insert(static_cast<std::uint32_t>(code[n].disp));
                break;
            }
        }
    }
    if (origins.size() != 1)
        throw std::runtime_error("the crosshair submitter at " + Rva(client, c.submitter) + " writes " + std::to_string(origins.size()) +
                                 " first records into its transform block, not one");
    return *origins.begin();
}

// The function at `at` opens on a byte flag test of rcx's object and a jnz,
// after the stack frame if it makes one.
bool OpensOnByteFlagTest(const Image& engine, Va at) {
    const std::vector<Insn> tail = Linear(engine, at, kPauseTailBytes);
    const std::size_t test = !tail.empty() && SubRsp(tail[0]) ? 1 : 0;
    return tail.size() > test + 1 && CmpByteZero(tail[test], kRcx) && Jnz(tail[test + 1]);
}

// call GetClientState; mov rcx, rax; ...; jmp IsPaused(client state).
bool HandsClientStateToFlagTest(const Image& engine, const std::vector<Insn>& code) {
    for (std::size_t k = 0; k + 2 < code.size() && k < kClientStateCallBy; ++k) {
        if (!DirectCall(code[k])) continue;
        const auto c = Copy(code[k + 1]);
        if (!c || c->first != kRcx || c->second != kRax) return false;
        for (std::size_t n = k + 2; n < code.size() && n <= k + 1 + kTailJumpReach; ++n)
            if (Jmp(code[n])) return OpensOnByteFlagTest(engine, Target(code[n]));
        return false;
    }
    return false;
}

// CViewRender's world-to-screen getter: movsx rax, dl; mov rax, [rcx + rax*8 + disp]; ret.
bool AsMatrixGetter(const Image& client, Va method) {
    const std::vector<Insn> code = Linear(client, method, kGetterBytes);
    if (code.size() != 3) return false;
    const Insn& widen = code[0];
    const Insn& load = code[1];
    return widen.opcode == 0x0F && widen.opcode2 == 0xBE && widen.rexW && widen.mod == 3 && widen.reg == kRax && widen.rm == kRdx &&
           load.opcode == 0x8B && load.rexW && load.reg == kRax && load.Memory() && load.base == kRcx && load.index == kRax &&
           code[2].opcode == 0xC3;
}

// xor edx, edx in either encoding.
bool ZeroesEdx(const Insn& i) { return (i.opcode == 0x33 || i.opcode == 0x31) && i.mod == 3 && i.reg == kRdx && i.rm == kRdx; }
// mov dword [base], r32, with no index or displacement.
bool StoresDwordAt(const Insn& i, const std::set<int>& bases) {
    return i.opcode == 0x89 && !i.rexW && i.Memory() && i.index == Insn::kNone && i.disp == 0 && bases.count(i.base);
}

// WorldToScreen's shape: the matrix fetched through the getter slot with index
// 0 as its first call, handed straight to a direct call, and the pixels stored
// through registers that still hold its first two arguments.
bool AsWorldToScreen(const Image& client, Va f, std::uint32_t slot) {
    const std::vector<Insn> code = Linear(client, f, kWorldToScreenBytes);
    std::set<int> x{kRcx}, y{kRdx};
    std::size_t k = 0;
    bool zeroed = false;
    for (; k < code.size() && !Call(code[k]); ++k) {
        const Insn& i = code[k];
        if (ZeroesEdx(i)) zeroed = true;
        if (const auto c = Copy(i)) {
            const bool fromX = x.count(c->second) != 0, fromY = y.count(c->second) != 0;
            x.erase(c->first), y.erase(c->first);
            if (fromX) x.insert(c->first);
            if (fromY) y.insert(c->first);
        } else if (const int w = Written(i); w >= 0) {
            x.erase(w), y.erase(w);
        }
    }
    if (k == code.size() || !zeroed || !IndirectCall(code[k]) || !code[k].Memory() || code[k].base != kRax ||
        static_cast<std::uint32_t>(code[k].disp) != slot)
        return false;
    for (int r : kCallClobbered) x.erase(r), y.erase(r);
    std::size_t n = k + 1;
    for (; n < code.size() && !Call(code[n]); ++n)
        if (const int w = Written(code[n]); w >= 0) x.erase(w), y.erase(w);
    if (n == code.size() || !DirectCall(code[n])) return false;
    bool storedX = false, storedY = false;
    for (std::size_t m = n + 1; m < code.size() && !Call(code[m]); ++m) {
        storedX = storedX || StoresDwordAt(code[m], x);
        storedY = storedY || StoresDwordAt(code[m], y);
        if (const int w = Written(code[m]); w >= 0) x.erase(w), y.erase(w);
    }
    return storedX && storedY;
}

// lea r64, [rsp + disp].
std::optional<std::int32_t> LeaStack(const Insn& i, int reg) {
    if (i.opcode == 0x8D && i.rexW && i.reg == reg && i.Memory() && i.base == kRsp && i.index == Insn::kNone) return i.disp;
    return std::nullopt;
}

// The trace wrapper: a Ray_t built on the stack by its first call, then
// handed in rdx to a virtual call on the interface loaded from `global`.
bool AsTraceWrapper(const Image& client, Va f, Va global) {
    const std::vector<Insn> code = Linear(client, f, kTraceWrapperBytes);
    std::optional<std::int32_t> ray;
    std::size_t k = 0;
    for (; k < code.size() && !Call(code[k]); ++k)
        if (const auto d = LeaStack(code[k], kRcx)) ray = d;
    if (k == code.size() || !ray || !DirectCall(code[k])) return false;
    bool loaded = false;
    std::optional<std::int32_t> handed;
    for (++k; k < code.size(); ++k) {
        const Insn& i = code[k];
        if (i.opcode == 0x8B && i.rexW && i.reg == kRcx && i.RipRelative() && i.RipTarget() == global) loaded = true;
        if (const auto d = LeaStack(i, kRdx)) handed = d;
        if (Call(i)) return loaded && handed == ray && IndirectCall(i) && i.Memory() && i.base == kRax;
    }
    return false;
}

// TraceLine: start and end handed on untouched, its third argument kept, a
// trace_t on its stack handed to the wrapper as the sixth argument with the
// mask as the fifth, then the hit point copied out of the trace_t through the
// kept register and the fraction loaded into xmm0 last. What it reads is the
// trace_t's layout.
struct TraceLineShape {
    std::uint32_t mask = 0;
    std::uint32_t endpos = 0;
    std::uint32_t fraction = 0;
};

std::optional<TraceLineShape> AsTraceLine(const Image& client, Va f, Va wrapper) {
    const std::vector<Insn> code = Linear(client, f, kTraceLineBytes);
    std::set<int> hit{kR8};
    std::optional<std::int32_t> pending, trace;
    std::optional<std::uint32_t> mask;
    std::size_t k = 0;
    for (; k < code.size() && !Call(code[k]); ++k) {
        const Insn& i = code[k];
        if (const auto d = LeaStack(i, kRax)) pending = d;
        if (StoreQword(i) && i.reg == kRax && i.base == kRsp && i.index == Insn::kNone && i.disp == 0x28) trace = pending;
        if (i.opcode == 0xC7 && i.Memory() && i.base == kRsp && i.index == Insn::kNone && i.disp == 0x20) mask = i.imm32;
        const auto c = Copy(i);
        const int w = c ? c->first : Written(i);
        if (w == kRcx || w == kRdx) return std::nullopt;
        if (w >= 0 && !(c && hit.count(c->second))) hit.erase(w);
        if (c && hit.count(c->second)) hit.insert(c->first);
    }
    if (k == code.size() || !DirectCall(code[k]) || Target(code[k]) != wrapper || !trace || !mask) return std::nullopt;
    for (int r : kCallClobbered) hit.erase(r);
    std::map<int, std::int32_t> loaded;
    std::map<std::int32_t, std::int32_t> stored;
    std::optional<std::int32_t> fraction;
    for (++k; k < code.size() && code[k].opcode != 0xC3; ++k) {
        const Insn& i = code[k];
        if (Call(i)) return std::nullopt;
        if (XmmLoad(i)) {
            if (i.base == kRsp && i.index == Insn::kNone) loaded[i.reg] = i.disp;
            else loaded.erase(i.reg);
            fraction = i.reg == 0 && loaded.count(0) ? std::optional<std::int32_t>(i.disp) : std::nullopt;
        }
        if (XmmStore(i) && hit.count(i.base) && i.index == Insn::kNone && loaded.count(i.reg)) stored[i.disp] = loaded[i.reg];
        if (const int w = Written(i); w >= 0) hit.erase(w);
    }
    if (stored.size() != 3 || !stored.count(0) || !stored.count(4) || !stored.count(8) || !fraction) return std::nullopt;
    if (stored[4] != stored[0] + 4 || stored[8] != stored[0] + 8 || stored[0] < *trace || *fraction < *trace) return std::nullopt;
    return TraceLineShape{*mask, static_cast<std::uint32_t>(stored[0] - *trace), static_cast<std::uint32_t>(*fraction - *trace)};
}

// The dwords BuildRenderView copies from the setup into the render view through
// a general register: the render view's offset to the setup's. Any instruction
// but a mov or an SSE move between the load and the store drops the copy, since
// it may change the register.
std::map<std::uint32_t, std::uint32_t> DwordCopies(const Image& client, Va buildRenderView) {
    std::set<int> setup{kRcx}, out{kRdx};
    std::map<int, std::uint32_t> loaded;
    std::map<std::uint32_t, std::uint32_t> copies;
    for (const Insn& i : Linear(client, buildRenderView, kBuildRenderViewBytes)) {
        if (Call(i)) {
            for (int v : kCallClobbered) setup.erase(v), out.erase(v), loaded.erase(v);
            continue;
        }
        const bool field = i.Memory() && i.index == Insn::kNone && !i.rexW && !i.prefix66 && i.disp >= 0;
        if (field && i.opcode == 0x89 && out.count(i.base) && loaded.count(i.reg))
            copies[static_cast<std::uint32_t>(i.disp)] = loaded[i.reg];
        const bool fromSetup = field && i.opcode == 0x8B && setup.count(i.base);
        FollowRegisters(i, setup, out);
        if (fromSetup) loaded[i.reg] = static_cast<std::uint32_t>(i.disp);
        else if (i.opcode != 0x8B && i.opcode != 0x89 && !XmmLoad(i) && !XmmStore(i)) loaded.clear();
        else if (const int w = Written(i); w >= 0) loaded.erase(w);
    }
    return copies;
}

// Where the setup holds the three floats the render view has at `at`, when all
// three are copied from one run of it.
std::optional<std::uint32_t> CopiedVector(const std::map<std::uint32_t, std::uint32_t>& copies, std::uint32_t at) {
    const auto first = copies.find(at);
    if (first == copies.end()) return std::nullopt;
    for (std::uint32_t d = sizeof(float); d < kVectorBytes; d += sizeof(float)) {
        const auto next = copies.find(at + d);
        if (next == copies.end() || next->second != first->second + d) return std::nullopt;
    }
    return first->second;
}

// The render view's origin and angles handed to a matrix maker as
// AngleMatrix(angles, origin, out), by a run whose third direct call is one of `drawers`.
struct PlacedPair {
    std::uint32_t origin = 0;
    std::uint32_t angles = 0;
    auto operator<=>(const PlacedPair&) const = default;
};

std::set<PlacedPair> PairsPlacedFor(const Image& client, Va renderView, const std::set<Va>& drawers) {
    std::set<PlacedPair> pairs;
    const std::vector<Insn> code = Linear(client, renderView, kRenderViewWalkBytes);
    // The last pair handed to a direct call, and the direct calls since.
    std::optional<PlacedPair> placed;
    int calls = 0;
    std::optional<Insn> origin, angles;
    for (const Insn& i : code) {
        if (LeaOff(i, kRdx)) origin = i;
        else if (LeaOff(i, kRcx)) angles = i;
        if (!Call(i)) continue;
        if (!DirectCall(i)) {
            placed.reset();
        } else if (placed && ++calls == 2 && drawers.count(Target(i))) {
            pairs.insert(*placed);
            placed.reset();
        } else if (origin && angles && origin->base == angles->base && origin->disp > 0 && angles->disp > 0) {
            placed = PlacedPair{static_cast<std::uint32_t>(origin->disp), static_cast<std::uint32_t>(angles->disp)};
            calls = 0;
        }
        origin.reset();
        angles.reset();
    }
    return pairs;
}

}  // namespace

CockpitFound FindCockpit(const Image& client, const RenderFound& render) {
    // client.dll holds the name more than once, and more than one function asks
    // a model for the attachment; the cockpit's is the one RenderView's callees call.
    constexpr char kName[] = "CAMERA_BASE";
    std::set<Va> getters;
    for (Va name : client.FindAll(kName, sizeof(kName)))
        for (Va f : client.FunctionsReferring(name))
            for (const Insn& i : Linear(client, f, kMethodBytes))
                if (LeaRip(i, name)) getters.insert(f);
    if (getters.empty()) throw std::runtime_error("no function of client.dll asks for the cockpit's CAMERA_BASE attachment");
    std::set<Va> drawers;
    for (Va callee : source::WalkFunction(client, render.renderView, kRenderViewWalkBytes).calls) {
        if (!client.InCode(callee)) continue;
        for (const Insn& i : Linear(client, callee, kMethodBytes))
            if (DirectCall(i) && getters.count(Target(i))) drawers.insert(callee);
    }
    const std::map<std::uint32_t, std::uint32_t> copies = DwordCopies(client, render.buildRenderView);
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const PlacedPair& p : PairsPlacedFor(client, render.renderView, drawers)) {
        const auto origin = CopiedVector(copies, p.origin), angles = CopiedVector(copies, p.angles);
        if (origin && angles) found.insert({*origin, *angles});
    }
    if (found.size() != 1)
        throw std::runtime_error("RenderView at " + Rva(client, render.renderView) + " places the cockpit by " + std::to_string(found.size()) +
                                 " pairs of vectors BuildRenderView copies from the setup, not one");
    return {found.begin()->first, found.begin()->second};
}

WorldToScreenFound FindWorldToScreen(const Image& client, Va viewRenderVtable) {
    const std::vector<Va> methods = client.Methods(viewRenderVtable, kViewRenderSlots);
    std::set<std::uint32_t> slots;
    for (std::size_t s = 0; s < methods.size(); ++s)
        if (AsMatrixGetter(client, methods[s])) slots.insert(static_cast<std::uint32_t>(s * sizeof(Va)));
    if (slots.size() != 1)
        throw std::runtime_error(std::to_string(slots.size()) + " CViewRender methods hand back one of an indexed pointer array, not one");
    const std::uint32_t slot = *slots.begin();
    // call qword [rax + slot], short or long displacement.
    std::vector<Va> sites;
    if (slot < 0x80) {
        const std::uint8_t call[] = {0xFF, 0x50, static_cast<std::uint8_t>(slot)};
        sites = client.FindAll(call, sizeof(call));
    } else {
        std::uint8_t call[6] = {0xFF, 0x90};
        std::memcpy(call + 2, &slot, sizeof(slot));
        sites = client.FindAll(call, sizeof(call));
    }
    std::set<Va> functions, found;
    for (Va at : sites)
        if (client.InCode(at))
            if (const Va f = client.FunctionOf(at)) functions.insert(f);
    for (Va f : functions)
        if (AsWorldToScreen(client, f, slot)) found.insert(f);
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " functions fetch the world-to-screen matrix through CViewRender +" + Hex(slot) +
                                 " and store two pixels through their first two arguments, not one");
    return {*found.begin(), slot};
}

AimTraceFound FindAimTrace(const Image& client) {
    const Va name = client.String("EngineTraceClient004");
    if (!name) throw std::runtime_error("client.dll does not name EngineTraceClient004");
    std::set<Va> globals;
    for (Va f : client.FunctionsReferring(name)) {
        const std::vector<Insn> code = Linear(client, f, kRegistrationBytes);
        for (std::size_t k = 0; k + 2 < code.size(); ++k) {
            if (!LeaRip(code[k], name) || code[k].reg != kRcx) continue;
            std::size_t n = k + 1;
            for (; n < code.size() && n <= k + kArgumentReach && !Call(code[n]); ++n) {}
            if (n + 1 >= code.size() || !Call(code[n])) continue;
            const Insn& store = code[n + 1];
            if (StoreQword(store) && store.reg == kRax && store.RipRelative()) globals.insert(store.RipTarget());
        }
    }
    if (globals.size() != 1)
        throw std::runtime_error("client.dll keeps EngineTraceClient004 in " + std::to_string(globals.size()) + " globals, not one");
    AimTraceFound t;
    t.engineTrace = *globals.begin();
    // More than one wrapper builds a Ray_t for the interface; the one wanted is
    // the one a TraceLine calls.
    std::map<std::pair<Va, Va>, TraceLineShape> found;
    for (Va w : client.FunctionsReferring(t.engineTrace)) {
        if (!AsTraceWrapper(client, w, t.engineTrace)) continue;
        for (Va f : client.FunctionsReferring(w))
            if (const auto shape = AsTraceLine(client, f, w)) found[{w, f}] = *shape;
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) +
                                 " functions hand EngineTraceClient004 a Ray_t through a wrapper, copy out the hit point and return the fraction, not one");
    t.wrapper = found.begin()->first.first;
    t.traceLine = found.begin()->first.second;
    t.mask = found.begin()->second.mask;
    t.endpos = found.begin()->second.endpos;
    t.fraction = found.begin()->second.fraction;
    return t;
}

std::string Rva(const Image& image, Va va) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "RVA 0x%llx", static_cast<unsigned long long>(va - image.Base()));
    return buf;
}

RenderFound FindRender(const Image& client) {
    const std::vector<Va> vtables = client.Vtables(".?AVCViewRender@@");
    if (vtables.size() != 1)
        throw std::runtime_error("client.dll has " + std::to_string(vtables.size()) + " CViewRender vtables, not one");
    RenderFound r;
    r.vtable = vtables.front();
    const std::vector<Va> methods = client.Methods(r.vtable, kViewRenderSlots);
    const RenderShape render = FindRenderMethod(client, methods);
    r.render = render.function;
    r.mainView = render.mainView;
    if (render.slot % sizeof(Va) != 0 || render.slot / sizeof(Va) >= methods.size())
        throw std::runtime_error("Render's virtual call at +" + Hex(render.slot) + " is not a CViewRender slot");
    r.renderView = methods[render.slot / sizeof(Va)];
    FindUpdater(client, r);
    ReadSetup(client, r);
    return r;
}

CrosshairFound FindCrosshair(const Image& client, Va renderView) {
    const std::set<InstanceMaker> makers = InstanceMakers(client, renderView);
    if (makers.size() != 1) {
        std::set<Va> submitters;
        for (const InstanceMaker& m : makers) submitters.insert(m.submitter);
        throw std::runtime_error(std::to_string(submitters.size()) + " of RenderView's callees make RUI instances and hand each to a filler (" +
                                 std::to_string(makers.size()) + " shapes), not one");
    }
    const InstanceMaker& m = *makers.begin();
    CrosshairFound c;
    c.submitter = m.submitter;
    c.filler = m.filler;
    c.transform = m.transform;
    c.size = m.size;
    c.blockOrigin = BlockOrigin(client, c);
    return c;
}

ShotTraceFound FindShotTrace(const Image& client, const AimTraceFound& aim) {
    const std::vector<Va> filters = client.Vtables(".?AVCTraceFilterSimple@@");
    if (filters.size() != 1) throw std::runtime_error("client.dll has " + std::to_string(filters.size()) + " CTraceFilterSimple vtables, not one");
    Va ray = 0;
    for (const Insn& i : Linear(client, aim.wrapper, kTraceWrapperBytes))
        if (DirectCall(i)) {
            ray = Target(i);
            break;
        }
    const auto makesFilter = [&](Va f) {
        const std::vector<Insn> code = Linear(client, f, 1);
        return !code.empty() && LeaRip(code.front(), filters.front());
    };
    std::set<Va> found;
    for (Va f : client.FunctionsReferring(aim.engineTrace)) {
        const std::vector<Insn> code = Linear(client, f, kTraceWrapperBytes);
        std::int32_t frame = 0;  // from the stack pointer up to the return address
        bool rays = false, filtered = false;
        std::set<std::int32_t> taken;
        for (const Insn& i : code) {
            if (i.opcode >= 0x50 && i.opcode <= 0x57) frame += 8;
            if ((i.opcode == 0x83 || i.opcode == 0x81) && i.mod == 3 && i.rm == kRsp && i.reg == 5) frame += static_cast<std::int32_t>(i.imm);
            const bool reads = i.opcode == 0x8B || (i.opcode == 0x0F && i.opcode2 == 0xB6);
            if (reads && i.Memory() && i.base == kRsp && i.index == Insn::kNone) taken.insert(i.disp - frame);
            if (DirectCall(i) && Target(i) == ray) rays = true;
            else if (DirectCall(i) && makesFilter(Target(i))) filtered = true;
            else if (IndirectCall(i)) {
                // The fifth argument to the ninth, which are on the stack.
                if (rays && filtered && std::set<std::int32_t>{0x28, 0x30, 0x38, 0x40, 0x48} == taken) found.insert(f);
                break;
            }
        }
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " functions of client.dll trace with a mask and an entity to leave out that they are handed, not one");

    const Va name = client.String("TRACE_MASK_SHOT");
    if (!name) throw std::runtime_error("client.dll does not name TRACE_MASK_SHOT");
    std::set<std::uint32_t> masks;
    for (Va f : client.FunctionsReferring(name)) {
        const std::vector<Insn> code = Linear(client, f, kRegistrationBytes);
        for (std::size_t k = 0; k < code.size(); ++k) {
            if (!LeaRip(code[k], name)) continue;
            // The name is pushed by the first call after it and the value by the second.
            for (std::size_t n = k + 1, calls = 0; n < code.size() && calls < 2; ++n) {
                if (Call(code[n])) ++calls;
                else if (calls == 1 && code[n].opcode == 0xB8 + kRdx && code[n].reg == kRdx && !code[n].rexW) masks.insert(code[n].imm32);
            }
        }
    }
    if (masks.size() != 1) throw std::runtime_error("client.dll gives TRACE_MASK_SHOT " + std::to_string(masks.size()) + " values, not one");
    return {*found.begin(), *masks.begin()};
}

Va FindViewPlayer(const Image& client) {
    const Va name = client.String("ScriptGetLocalViewPlayer");
    if (!name) throw std::runtime_error("client.dll does not name ScriptGetLocalViewPlayer");
    std::set<Va> getters;
    for (Va f : client.FunctionsReferring(name)) {
        const std::vector<Insn> code = Linear(client, f, kRegistrationBytes);
        for (std::size_t k = 0; k < code.size(); ++k) {
            if (!LeaRip(code[k], name)) continue;
            for (std::size_t n = k + 1; n < code.size() && !Call(code[n]); ++n) {
                if (code[n].opcode != 0x8D || !code[n].RipRelative() || !client.InCode(code[n].RipTarget())) continue;
                const std::vector<Insn> script = Linear(client, code[n].RipTarget(), kGetterBytes);
                if (const auto call = FirstCallIsDirect(script, 0, script.size())) getters.insert(Target(script[*call]));
                break;
            }
        }
    }
    if (getters.size() != 1)
        throw std::runtime_error(std::to_string(getters.size()) + " functions are called first by ScriptGetLocalViewPlayer, not one");
    return *getters.begin();
}

std::uint32_t FindIsTitan(const Image& client) {
    const Va titan = client.String("IsTitan"), low = client.String("LowHealth");
    if (!titan || !low) throw std::runtime_error("client.dll does not name the sound controllers IsTitan and LowHealth");
    std::set<std::uint32_t> slots;
    for (Va f : client.FunctionsReferring(low)) {
        const std::vector<Insn> code = Linear(client, f, kSoundControllerBytes);
        std::optional<std::uint32_t> asked;
        for (const Insn& i : code) {
            if (!asked && IndirectCall(i) && i.Memory() && PlainBase(i) && i.disp > 0) asked = static_cast<std::uint32_t>(i.disp);
            if (LeaRip(i, titan)) {
                if (asked) slots.insert(*asked);
                break;
            }
        }
    }
    if (slots.size() != 1)
        throw std::runtime_error(std::to_string(slots.size()) + " functions of client.dll ask a player for what the sound controller IsTitan is set to, not one");
    return *slots.begin();
}

std::uint32_t FindNetvar(const Image& client, const char* name) {
    const Va text = client.String(name);
    if (!text) throw std::runtime_error(std::string("client.dll does not name the networked variable ") + name);
    std::set<std::uint32_t> offsets;
    for (Va f : client.FunctionsReferring(text)) {
        const std::vector<Insn> code = Linear(client, f, kRegistrationBytes);
        for (std::size_t k = 0; k < code.size(); ++k) {
            if (!LeaRip(code[k], text) || code[k].reg != kRdx) continue;
            for (std::size_t n = k + 1; n < code.size() && n <= k + kArgumentReach; ++n) {
                const Insn& i = code[n];
                if (Call(i)) break;
                if (MovR8dImm(i)) {
                    offsets.insert(i.imm32);
                    break;
                }
            }
        }
    }
    if (offsets.size() != 1)
        throw std::runtime_error(std::string("client.dll registers ") + name + " at " + std::to_string(offsets.size()) +
                                 " offsets, not one");
    return *offsets.begin();
}

EngineFound FindEngine(const Image& engine, Va engineClientVtable) {
    const Va dedicated = engine.String("Dedicated Server");
    if (!dedicated) throw std::runtime_error("engine.dll does not name \"Dedicated Server\"");
    std::set<Va> levelNames, paused;
    for (Va m : engine.Methods(engineClientVtable, kEngineClientSlots)) {
        const std::vector<Insn> code = Linear(engine, m, kEngineMethodBytes);
        for (const Insn& i : code)
            if (LeaRip(i, dedicated)) levelNames.insert(m);
        if (HandsClientStateToFlagTest(engine, code)) paused.insert(m);
    }
    if (levelNames.size() != 1)
        throw std::runtime_error(std::to_string(levelNames.size()) + " IVEngineClient methods name \"Dedicated Server\", not one");
    if (paused.size() != 1)
        throw std::runtime_error(std::to_string(paused.size()) +
                                 " IVEngineClient methods hand the client state to a method opening on a byte flag test, not one");
    return {*levelNames.begin(), *paused.begin()};
}

}  // namespace uht::respawn
