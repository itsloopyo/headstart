// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "discovery_steps.h"

namespace uht::bugbear {
namespace {

using namespace insn;
using detail::Steps;

// The 32-bit FNV-1a hash the engine knows a state machine's states by, over
// the name's bytes taken as signed chars.
std::uint32_t Fnv1a(const std::string& name) {
    constexpr std::uint32_t kOffsetBasis = 0x811C9DC5;
    constexpr std::uint32_t kPrime = 0x01000193;
    std::uint32_t h = kOffsetBasis;
    for (char c : name) h = (h ^ static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<signed char>(c)))) * kPrime;
    return h;
}

struct ValueSteps : Steps {
    // The functions that store `vtable` into a new object, and the one static
    // their callers store the result into; `size` gets the allocation each
    // caller makes for it.
    bool SingletonStatic(const std::string& what, std::uint32_t vtable, std::uint32_t& out, std::uint32_t& size) {
        std::set<std::uint32_t> ctors;
        for (const Ref& r : an.RipTo(vtable)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (fn != 0) ctors.insert(fn);
        }
        return CtorStatic(what, ctors, out, size);
    }

    // The countdown tick:
    //   cmp dword [this+countdown], 0 ; jl done
    //   cmp dword [this+phase], N ; ... jne
    //   mov dword [this+phase], N+1 ; call SetRaceStarted
    // or, from the build of 2026-12-10, which first corrects the countdown
    // for the network clock in a call that returns it:
    //   cmp dword [this+phase], N ; ... jne
    //   mov edx, [this+countdown] ; mov rcx, [rip+static] ; call
    //   test eax, eax ; js done ; [mov cl, imm8]
    //   mov dword [this+phase], N+1 ; call SetRaceStarted
    // (the two loads in either order, and only moves, the build's spills,
    // around the jne, both branches landing past the write) where SetRaceStarted is the leaf
    // `mov [rip+flag], cl ; ret`, and the object is the singleton because
    // something reads the phase through it.
    bool CountdownPhase(const std::string& singleton, profile::Chain& out) {
        std::uint32_t vt = 0, st = 0, size = 0;
        if (!FindVtable(img, MangledClass(singleton), vt, fail)) return false;
        if (!SingletonStatic(singleton, vt, st, size)) return false;

        std::set<std::uint32_t> setters;
        static const std::uint8_t kSetterHead[] = {0x88, 0x0D};
        for (std::uint32_t hit : img.Find(img.Text(), kSetterHead, 2))
            if (img.Text().Contains(hit, 7) && img.U8(hit + 6) == 0xC3) setters.insert(hit);
        struct Tick {
            std::uint32_t setter, phase, countdown, from, to;
        };
        std::vector<Tick> ticks;
        for (std::uint32_t s : setters) {
            for (const Ref& c : an.RelTo(s)) {
                const std::uint32_t fn = an.PrimaryOf(c.site);
                if (fn == 0) continue;
                const Insns& body = an.Function(fn);
                const std::size_t i = Analysis::IndexOf(body, c.site);
                if (i == SIZE_MAX || !IsCall(body[i])) continue;
                std::size_t w = SIZE_MAX;
                for (std::size_t k = i; k-- > 0 && i - k <= 2;)
                    if (IsMovDwordImm(body[k])) {
                        w = k;
                        break;
                    }
                if (w == SIZE_MAX) continue;
                const cameraunlock::memory::Insn& write = body[w];
                if (!IsField(write)) continue;
                const auto ComparesPhase = [&](std::size_t below) {
                    for (std::size_t k = below; k-- > 0 && below - k <= 8;) {
                        const cameraunlock::memory::Insn& in = body[k];
                        if (IsCmpDwordImm8(in) && in.IsMem(write.base) && in.disp == write.disp) return k;
                    }
                    return SIZE_MAX;
                };
                std::size_t cmpPhase = ComparesPhase(w);
                std::size_t countdown = SIZE_MAX;  // the instruction reading the countdown
                if (cmpPhase != SIZE_MAX && cmpPhase >= 2) {
                    const cameraunlock::memory::Insn& jl = body[cmpPhase - 1];
                    const cameraunlock::memory::Insn& cmpCd = body[cmpPhase - 2];
                    const bool isJl = jl.relative && (IsTwoByte(jl, 0x8C) || jl.opcode == 0x7C);
                    if (isJl && IsCmpDwordImm8(cmpCd) && cmpCd.IsMem(write.base) && cmpCd.imm == 0 && cmpCd.disp > 0) countdown = cmpPhase - 2;
                }
                if (countdown == SIZE_MAX) {
                    if (w < 6) continue;
                    std::size_t js = w - 1;
                    if (body[js].opcode == 0xB1 && !body[js].rex) --js;  // mov cl, imm8
                    const cameraunlock::memory::Insn& sign = body[js];
                    const cameraunlock::memory::Insn& test = body[js - 1];
                    const std::uint32_t past = write.rva + write.len;  // where a branch skipping the write lands, or beyond
                    const bool isJs = sign.relative && (IsTwoByte(sign, 0x88) || sign.opcode == 0x78) && sign.target >= past;
                    const bool testEax = test.opcode == 0x85 && test.mod == 3 && test.reg == kRax && test.rm == kRax;
                    if (!isJs || !testEax || !IsCall(body[js - 2])) continue;
                    const auto LoadsCountdown = [&](const cameraunlock::memory::Insn& in) {
                        return in.opcode == 0x8B && !in.rex_w && in.reg == kRdx && in.IsMem(write.base) && in.disp > 0 &&
                               in.index == cameraunlock::memory::Insn::kNone;
                    };
                    const auto LoadsStatic = [&](const cameraunlock::memory::Insn& in) { return IsMovRegFromMem(in, kRcx) && in.IsRipRelative(); };
                    const std::size_t a = js - 4, b = js - 3;
                    std::size_t staticLoad = SIZE_MAX;
                    if (LoadsCountdown(body[a]) && LoadsStatic(body[b])) {
                        countdown = a;
                        staticLoad = b;
                    } else if (LoadsStatic(body[a]) && LoadsCountdown(body[b])) {
                        staticLoad = a;
                        countdown = b;
                    } else {
                        continue;
                    }
                    if (!Held(fn, kRdx, {body[countdown].rva})[js - 2] || !Held(fn, kRcx, {body[staticLoad].rva})[js - 2]) continue;
                    cmpPhase = ComparesPhase(a);
                    if (cmpPhase == SIZE_MAX) continue;
                    // Between the compare and the loads, one jne past the write
                    // and nothing but moves, which leave the flags as they are.
                    bool jne = false, other = false;
                    for (std::size_t k = cmpPhase + 1; k < a; ++k) {
                        const cameraunlock::memory::Insn& in = body[k];
                        if (!jne && in.relative && (in.opcode == 0x75 || IsTwoByte(in, 0x85)) && in.target >= past) jne = true;
                        else if (in.opcode != 0x89 && in.opcode != 0x8B) other = true;
                    }
                    if (!jne || other) continue;
                }
                // The object held from the first of the two reads through both.
                const std::vector<bool> object = Held(fn, write.base, {body[std::min(countdown, cmpPhase)].rva});
                if (!object[std::max(countdown, cmpPhase)] || !object[w]) continue;
                const std::int64_t from = body[cmpPhase].imm;
                if (from <= 0 || write.imm != from + 1) continue;
                ticks.push_back({s, static_cast<std::uint32_t>(write.disp), static_cast<std::uint32_t>(body[countdown].disp),
                                 static_cast<std::uint32_t>(from), static_cast<std::uint32_t>(write.imm)});
            }
        }
        if (ticks.size() != 1) return fail("race phase: expected one countdown tick, found %zu", ticks.size());
        const Tick& tk = ticks[0];
        std::vector<Ref> setterCalls;
        if (!CallsTo(tk.setter, "race phase setter", setterCalls)) return false;
        if (tk.phase + 4 > size || tk.countdown + 4 > size)
            return fail("race phase: +0x%X / +0x%X do not fit a %s of 0x%X bytes", tk.phase, tk.countdown, singleton.c_str(), size);
        bool owned = false;
        for (const Ref& r : an.RipTo(st)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (fn == 0 || owned) continue;
            const Insns& body = an.Function(fn);
            const std::size_t i = Analysis::IndexOf(body, r.site);
            if (i == SIZE_MAX || body[i].opcode != 0x8B || !body[i].rex_w) continue;
            const int reg = body[i].reg;
            for (std::size_t k = i + 1; k < body.size() && k <= i + 8; ++k) {
                if (body[k].IsMem(reg) && body[k].disp == static_cast<std::int64_t>(tk.phase)) {
                    owned = Held(fn, reg, {body[i].rva})[k];
                    break;
                }
                if (Clobbers(body[k], reg)) break;
            }
        }
        if (!owned) return fail("race phase: nothing reads +0x%X through the %s static", tk.phase, singleton.c_str());
        out = {st, {tk.phase}, profile::Chain::Width::U32, {tk.from, tk.to}};
        return true;
    }

    // SetPaused, the one function naming both events (another may name one:
    // Wreckfest's function clearing the race started flag names the resume),
    // opens with
    //   call get_owner ; mov rcx, rax ; ... ; call get_state
    // and compares and writes the pause byte through what get_state returns.
    bool PauseEvents(const std::vector<std::string>& events, profile::Chain& out) {
        auto functionsNaming = [&](const std::string& s) {
            std::set<std::uint32_t> fns;
            for (std::uint32_t str : img.Find(img.Rdata(), s.c_str(), s.size() + 1)) {
                for (const Ref& r : an.RipTo(str)) {
                    const std::uint32_t fn = an.PrimaryOf(r.site);
                    if (fn != 0) fns.insert(fn);
                }
            }
            return fns;
        };
        const std::set<std::uint32_t> enter = functionsNaming(events[0]);
        const std::set<std::uint32_t> exit = functionsNaming(events[1]);
        std::vector<std::uint32_t> both;
        std::set_intersection(enter.begin(), enter.end(), exit.begin(), exit.end(), std::back_inserter(both));
        if (both.size() != 1)
            return fail("pause: expected one function naming both pause events, found %zu (%zu name %s, %zu name %s)", both.size(),
                        enter.size(), events[0].c_str(), exit.size(), events[1].c_str());
        const Insns& body = an.Function(both[0]);

        std::vector<std::size_t> calls;
        for (std::size_t i = 0; i < body.size(); ++i)
            if (IsCall(body[i])) calls.push_back(i);
        if (calls.size() < 2) return fail("pause: SetPaused makes fewer than two calls");
        const std::size_t c0 = calls[0], c1 = calls[1];
        if (c0 + 1 >= body.size() || !IsMovRegReg(body[c0 + 1], kRcx, kRax) || !Held(both[0], kRax, {body[c0].rva})[c0 + 1])
            return fail("pause: the owner getter's result is not handed to the state getter");
        if (!Held(both[0], kRcx, {body[c0 + 1].rva})[c1])
            return fail("pause: rcx does not hold the owner getter's result on every path to the state getter at 0x%X", body[c1].rva);
        std::uint32_t st = 0, object = 0;
        if (!LeafLoadsStatic(an.Leaf(body[c0].target), st)) return fail("pause: the first call is not a static getter");
        if (!LeafReadsField(an.Leaf(body[c1].target), true, object)) return fail("pause: the second call is not a member getter");
        if (!img.Data().Contains(st, 8)) return fail("pause: the static is not in .data");

        // Only accesses through rax while it holds the state getter's result on every path.
        const std::uint32_t stateGetter = body[c1].target;
        std::set<std::uint32_t> stateCalls;
        for (std::size_t i : calls)
            if (body[i].target == stateGetter) stateCalls.insert(body[i].rva);
        const std::vector<bool> state = Held(both[0], kRax, stateCalls);
        std::set<std::uint32_t> cmpFlag, movFlag;
        for (std::size_t i = 0; i < body.size(); ++i) {
            const cameraunlock::memory::Insn& in = body[i];
            if (state[i] && in.IsMem(kRax) && in.disp >= 0) {
                if (in.opcode == 0x38) cmpFlag.insert(static_cast<std::uint32_t>(in.disp));
                if (in.opcode == 0x88) movFlag.insert(static_cast<std::uint32_t>(in.disp));
            }
        }
        if (cmpFlag.size() != 1 || movFlag != cmpFlag)
            return fail("pause: expected one byte compared and written, found %zu / %zu", cmpFlag.size(), movFlag.size());
        out = {st, {object, *cmpFlag.begin()}, profile::Chain::Width::U8, {}};
        return true;
    }

    // The assert loads the context from a static and calls through one of its
    // slots just ahead of naming itself:
    //   mov rax, [rip+context] ; call [rax+slot] ; cmp ... ; lea rcx, [rip+text]
    // The engine fills that slot once, from a lea of the getter, and the getter
    // is a leaf returning a static: `mov eax` for a u32, `mov al` or
    // `movzx eax, byte` for a u8.
    bool ContextGetter(const std::string& assertion, profile::Chain& out) {
        const std::string what = "context getter " + assertion;
        std::set<std::uint32_t> slots;
        for (std::uint32_t str : img.Find(img.Rdata(), assertion.data(), assertion.size())) {
            for (const Ref& r : an.RipTo(str)) {
                const std::uint32_t fn = an.PrimaryOf(r.site);
                if (fn == 0) continue;
                const Insns& body = an.Function(fn);
                const std::size_t i = Analysis::IndexOf(body, r.site);
                if (i == SIZE_MAX) continue;
                for (std::size_t k = i; k-- > 1 && i - k <= 12;) {
                    const cameraunlock::memory::Insn& call = body[k];
                    if (call.opcode != 0xFF || call.reg != 2 || !IsField(call)) continue;
                    const cameraunlock::memory::Insn& load = body[k - 1];
                    if (IsMovRegFromMem(load, call.base) && load.IsRipRelative() && img.Data().Contains(load.RipTarget(), 8) &&
                        Held(fn, call.base, {load.rva})[k])
                        slots.insert(static_cast<std::uint32_t>(call.disp));
                    break;
                }
            }
        }
        if (slots.size() != 1) return fail("%s: expected one context slot called ahead of the assert, found %zu", what.c_str(), slots.size());
        const std::uint32_t slot = *slots.begin();

        struct Found {
            std::uint32_t root;
            profile::Chain::Width width;
            bool operator<(const Found& o) const { return root < o.root || (root == o.root && width < o.width); }
        };
        std::set<Found> found;
        const Section& text = img.Text();
        for (std::uint32_t hit : img.Find(text, &slot, 4)) {
            for (std::uint32_t back = 2; back <= 3; ++back) {
                if (hit < text.rva + back) continue;
                cameraunlock::memory::Insn store;
                const std::uint32_t at = hit - back;
                if (!DecodeText(at, store) || at + store.len != hit + 4) continue;
                if (store.opcode != 0x89 || !store.rex_w || store.mod != 2 || store.index != cameraunlock::memory::Insn::kNone ||
                    store.disp != static_cast<std::int64_t>(slot))
                    continue;
                const std::uint32_t fn = an.PrimaryOf(at);
                if (fn == 0) continue;
                const Insns& body = an.Function(fn);
                const std::size_t i = Analysis::IndexOf(body, at);
                if (i == SIZE_MAX) continue;
                for (std::size_t k = i; k-- > 0 && i - k <= 3;) {
                    const cameraunlock::memory::Insn& lea = body[k];
                    if (!IsLea(lea, store.reg) || !lea.IsRipRelative()) {
                        if (Clobbers(lea, store.reg)) break;
                        continue;
                    }
                    if (!Held(fn, store.reg, {lea.rva})[i]) break;
                    const Insns leaf = an.Leaf(lea.RipTarget(), 2);
                    if (leaf.size() != 2 || !IsRet(leaf[1])) break;
                    const cameraunlock::memory::Insn& m = leaf[0];
                    if (m.reg != kRax || !m.IsRipRelative() || m.rex_w || m.opsize16) break;
                    if (m.opcode == 0x8B) found.insert({m.RipTarget(), profile::Chain::Width::U32});
                    else if (m.opcode == 0x8A || IsTwoByte(m, 0xB6)) found.insert({m.RipTarget(), profile::Chain::Width::U8});
                    break;
                }
            }
        }
        if (found.size() != 1)
            return fail("%s: expected one static getter stored in context slot +0x%X, found %zu", what.c_str(), slot, found.size());
        if (!img.Data().Contains(found.begin()->root, 4)) return fail("%s: the getter's static is not in .data", what.c_str());
        out = {found.begin()->root, {}, found.begin()->width, {}};
        return true;
    }

    struct Use {
        std::uint32_t fn;  // the function's primary; for code with no unwind data, the instruction itself
        cameraunlock::memory::Insn in;
    };

    // Every instruction with a rip-relative operand on `target`, found from the
    // raw bytes of .text (a ModRM of mod 00 rm 101 whose disp32 lands on it)
    // so that the leaves with no unwind data are counted too. A reference in a
    // function past the point its decode stopped is refused.
    bool RipUses(const std::string& what, std::uint32_t target, std::vector<Use>& out) {
        const Section& text = img.Text();
        // The instruction starting up to four bytes ahead of the ModRM at p
        // whose operand is that disp32 and lands on `target`.
        const auto decodeAt = [&](std::uint32_t p, std::int32_t disp, cameraunlock::memory::Insn& in) {
            for (std::uint32_t s = p - 1; s >= text.rva && s + 4 >= p; --s)
                if (DecodeText(s, in) && in.IsRipRelative() && in.disp == disp && in.RipTarget() == target)
                    return true;
            return false;
        };
        out.clear();
        for (std::uint32_t p = text.rva + 1; p + 5 <= text.rva + text.size; ++p) {
            if ((img.U8(p) & 0xC7) != 0x05) continue;
            const std::int32_t disp = static_cast<std::int32_t>(img.U32(p + 1));
            const std::int64_t imm = static_cast<std::int64_t>(target) - disp - (static_cast<std::int64_t>(p) + 5);
            if (imm != 0 && imm != 1 && imm != 2 && imm != 4) continue;
            cameraunlock::memory::Insn in;
            if (const std::uint32_t fn = an.PrimaryOf(p)) {
                if (const cameraunlock::memory::Insn* decoded = Covering(fn, p)) {
                    if (decoded->IsRipRelative() && decoded->RipTarget() == target) out.push_back({fn, *decoded});
                } else if (decodeAt(p, disp, in)) {
                    return fail("%s: a reference to 0x%X at 0x%X lies past where 0x%X decodes", what.c_str(), target, in.rva, fn);
                }
                continue;
            }
            if (decodeAt(p, disp, in)) out.push_back({in.rva, in});
        }
        return true;
    }

    // A byte cleared beside the started flag, which one function sets and
    // everything else only reads:
    //   started: the u8 static behind the context getter `assertion` names;
    //   teardown: the one function storing 0 to it with mov byte [rip+x], 0;
    //   the flag: of the other statics the teardown stores 0 to, the one with
    //   a mov byte [rip+x], 1 in exactly one other function and no other store.
    bool TeardownFlag(const std::string& assertion, profile::Chain& out) {
        const std::string what = "teardown flag " + assertion;
        profile::Chain started;
        if (!ContextGetter(assertion, started)) return false;
        if (started.width != profile::Chain::Width::U8) return fail("%s: the started flag 0x%X is not a byte", what.c_str(), started.root);

        const auto storesByte = [](const cameraunlock::memory::Insn& in, std::int64_t value) {
            return in.opcode == 0xC6 && in.reg == 0 && in.imm == value;
        };
        const auto readsByte = [](const cameraunlock::memory::Insn& in) {
            switch (in.opcode) {
                case 0x38: case 0x3A: case 0x84: case 0x8A: return true;
                case 0x80: return in.reg == 7;
                case 0xF6: return in.reg == 0;
                case 0x0F: return IsTwoByte(in, 0xB6) || IsTwoByte(in, 0xBE);
                default: return false;
            }
        };

        std::vector<Use> uses;
        if (!RipUses(what, started.root, uses)) return false;
        std::set<std::uint32_t> teardowns;
        for (const Use& u : uses)
            if (storesByte(u.in, 0)) teardowns.insert(u.fn);
        if (teardowns.size() != 1)
            return fail("%s: expected one function clearing the started flag 0x%X, found %zu", what.c_str(), started.root, teardowns.size());
        const std::uint32_t teardown = *teardowns.begin();
        if (an.PrimaryOf(teardown) != teardown)
            return fail("%s: the started flag 0x%X is cleared at 0x%X, in code with no unwind data", what.c_str(), started.root, teardown);

        // Read from the bytes, so a clear past where the teardown's decode
        // stopped is still a candidate, and RipUses then refuses it.
        std::set<std::uint32_t> cleared;
        const Section& text = img.Text();
        for (std::uint32_t at = text.rva; at + 7 <= text.rva + text.size; ++at) {
            if (img.U8(at) != 0xC6 || img.U8(at + 1) != 0x05 || img.U8(at + 6) != 0 || an.PrimaryOf(at) != teardown) continue;
            const auto target = static_cast<std::uint32_t>(static_cast<std::int64_t>(at) + 7 + static_cast<std::int32_t>(img.U32(at + 2)));
            if (target != started.root && img.Data().Contains(target, 1)) cleared.insert(target);
        }

        std::vector<std::uint32_t> flags;
        for (std::uint32_t c : cleared) {
            if (!RipUses(what, c, uses)) return false;
            std::set<std::uint32_t> setters;
            bool onlyReads = true;
            for (const Use& u : uses) {
                if (u.fn == teardown) continue;
                if (storesByte(u.in, 1)) setters.insert(u.fn);
                else if (!readsByte(u.in)) onlyReads = false;
            }
            if (onlyReads && setters.size() == 1) flags.push_back(c);
        }
        if (flags.size() != 1)
            return fail("%s: expected one byte the teardown 0x%X clears that one other function sets and the rest only read, found %zu of %zu",
                        what.c_str(), teardown, flags.size(), cleared.size());
        out = {flags[0], {}, profile::Chain::Width::U8, {}};
        return true;
    }

    // An event handler's case for one event, where its argument sets a static:
    //   cmp r32, hash ; jne next_case ; ... ; setne byte [rip+flag]
    // The handlers that send the event load the hash with a mov, not a cmp.
    bool EventFlag(std::uint32_t event, profile::Chain& out) {
        char what[48];
        std::snprintf(what, sizeof(what), "event flag 0x%08X", event);
        std::set<std::uint32_t> flags;
        const Section& text = img.Text();
        for (std::uint32_t hit : img.Find(text, &event, 4)) {
            for (std::uint32_t back = 1; back <= 3; ++back) {
                cameraunlock::memory::Insn cmp;
                const std::uint32_t at = hit - back;
                if (!DecodeText(at, cmp) || at + cmp.len != hit + 4 || cmp.rex_w || cmp.opsize16) continue;
                const bool isCmp = (cmp.opcode == 0x81 && cmp.mod == 3 && cmp.reg == 7) || cmp.opcode == 0x3D;
                if (!isCmp) continue;
                cameraunlock::memory::Insn next;
                std::uint32_t pc = at + cmp.len;
                if (!DecodeText(pc, next) || !(next.opcode == 0x75 || IsTwoByte(next, 0x85))) break;
                pc += next.len;
                for (int n = 0; n < 4 && DecodeText(pc, next); ++n, pc += next.len) {
                    if (IsTwoByte(next, 0x95) && next.IsRipRelative()) {
                        flags.insert(next.RipTarget());
                        break;
                    }
                    if (next.relative || IsRet(next)) break;
                }
                break;
            }
        }
        if (flags.size() != 1)
            return fail("%s: expected one setne into a static in the case for the event, found %zu", what, flags.size());
        if (!img.Data().Contains(*flags.begin(), 1)) return fail("%s: the flag is not in .data", what);
        out = {*flags.begin(), {}, profile::Chain::Width::U8, {}};
        return true;
    }

    // A compiled state machine's current state. The engine registers each
    // machine's function next to its file name, in a static initializer:
    //   lea rax, [rip+name] ; mov [rsp+8], rax ; lea rax, [rip+fn] ; mov [rsp+10h], rax
    // and its dispatcher calls the function with the machine's state:
    //   mov r9d, [m+state] ; lea r8, [rbp+event] ; mov rdx, m ; lea rcx, [rip+context] ; call rax
    // wreckfest-headtracking's FindGameFlowMachine must accept exactly the same bytes.
    bool MachineState(const std::string& machine, const std::vector<std::string>& states, profile::Chain& out) {
        const std::string what = "machine state " + machine;
        const Section& text = img.Text();
        const Section& rdata = img.Rdata();
        const auto isName = [&](std::uint32_t at) { return at == rdata.rva || *img.At(at - 1) == 0; };
        const auto rip = [&](std::uint32_t disp) { return static_cast<std::uint32_t>(disp + 4 + static_cast<std::int32_t>(img.U32(disp))); };
        const auto bytes = [&](std::uint32_t at, std::initializer_list<std::uint8_t> want) {
            if (!text.Contains(at, want.size())) return false;
            for (std::uint8_t b : want)
                if (*img.At(at++) != b) return false;
            return true;
        };

        std::vector<std::uint32_t> truthy;
        for (const std::string& state : states) {
            bool named = false;
            for (std::uint32_t at : img.Find(rdata, state.c_str(), state.size() + 1)) named = named || isName(at);
            if (!named) return fail("%s: this build names no state %s", what.c_str(), state.c_str());
            truthy.push_back(Fnv1a(state));
        }

        std::set<std::uint32_t> names;
        for (std::uint32_t at : img.Find(rdata, machine.c_str(), machine.size() + 1))
            if (isName(at)) names.insert(at);
        if (names.empty()) return fail("%s: no such name in .rdata", what.c_str());
        std::set<std::uint32_t> fns;
        const std::uint8_t leaRax[] = {0x48, 0x8D, 0x05};
        for (std::uint32_t at : img.Find(text, leaRax, sizeof(leaRax))) {
            if (!text.Contains(at, 24) || names.count(rip(at + 3)) == 0) continue;
            if (!bytes(at + 7, {0x48, 0x89, 0x44, 0x24, 0x08}) || !bytes(at + 12, {0x48, 0x8D, 0x05}) ||
                !bytes(at + 19, {0x48, 0x89, 0x44, 0x24, 0x10}))
                continue;
            fns.insert(rip(at + 15));
        }
        if (fns.size() != 1) return fail("%s: expected one function registered under the name, found %zu", what.c_str(), fns.size());
        const std::uint32_t fn = *fns.begin();
        if (!text.Contains(fn, 1)) return fail("%s: the registered function 0x%X is not in .text", what.c_str(), fn);

        std::set<std::uint32_t> fields, contexts;
        std::size_t sites = 0;
        const std::uint8_t call[] = {0xFF, 0xD0};
        for (std::uint32_t hit : img.Find(text, call, sizeof(call))) {
            if (hit < text.rva + 18) continue;
            const std::uint32_t at = hit - 18;
            const std::uint8_t* b = img.At(at);
            const std::uint8_t m = b[2] & 7;
            if ((b[0] != 0x44 && b[0] != 0x45) || b[1] != 0x8B || (b[2] & 0xF8) != 0x48 || m == 4) continue;
            if (b[0] == 0x45 && (m == 0 || m == 1)) continue;  // r8 or r9, overwritten before the move to rdx
            if (b[4] != 0x4C || b[5] != 0x8D || b[6] != 0x45) continue;
            if (b[8] != (b[0] == 0x45 ? 0x49 : 0x48) || b[9] != 0x8B || b[10] != (0xD0 | m)) continue;
            if (b[11] != 0x48 || b[12] != 0x8D || b[13] != 0x0D) continue;
            fields.insert(b[3]);
            contexts.insert(rip(at + 14));
            ++sites;
        }
        if (fields.size() != 1 || contexts.size() != 1)
            return fail("%s: expected the dispatch calls to agree on one state field and one context, found %zu fields and %zu "
                        "contexts in %zu calls",
                        what.c_str(), fields.size(), contexts.size(), sites);
        const std::uint32_t field = *fields.begin();
        if (field == 0 || field >= 0x80) return fail("%s: the dispatch passes the state from +0x%X", what.c_str(), field);
        if (!img.Data().Contains(*contexts.begin(), 8)) return fail("%s: the dispatch's context is not in .data", what.c_str());
        out = {field, {}, profile::Chain::Width::U32, truthy, fn};
        return true;
    }
};

}  // namespace

bool RunRecipe(const Image& img, const Analysis& an, const profile::Recipe& recipe, profile::Chain& out, Fail& fail) {
    ValueSteps s{{img, an, fail}};
    switch (recipe.kind) {
        case profile::Recipe::Kind::CountdownPhase: return s.CountdownPhase(recipe.singleton, out);
        case profile::Recipe::Kind::PauseEvents: return s.PauseEvents(recipe.events, out);
        case profile::Recipe::Kind::ContextGetter: return s.ContextGetter(recipe.assertion, out);
        case profile::Recipe::Kind::EventFlag: return s.EventFlag(recipe.event, out);
        case profile::Recipe::Kind::MachineState: return s.MachineState(recipe.machine, recipe.states, out);
        case profile::Recipe::Kind::TeardownFlag: return s.TeardownFlag(recipe.assertion, out);
    }
    return fail("recipe: unknown kind");
}

}  // namespace uht::bugbear
