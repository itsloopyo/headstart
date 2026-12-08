// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_named.h"

#include <map>
#include <set>
#include <vector>

namespace uht::cry {
namespace {

// Instructions straight on from `at`, up to and including the first that
// leaves (ret, jmp, int3), at most `count`; nothing when one before that does
// not decode.
std::optional<std::vector<Insn>> Line(const Module& m, std::uintptr_t at, int count) {
    std::vector<Insn> out;
    for (int k = 0; k < count; ++k) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn)) return std::nullopt;
        out.push_back(insn);
        at += insn.h.len;
        const hde64s& h = insn.h;
        if (OneByte(h, 0xC3) || OneByte(h, 0xC2) || OneByte(h, 0xCC) || OneByte(h, 0xE9) || OneByte(h, 0xEB) ||
            (OneByte(h, 0xFF) && (h.modrm_reg == 4 || h.modrm_reg == 5)))
            break;
    }
    return out;
}

// Every lea of `text`, which must be in the module exactly once.
std::optional<std::vector<std::uintptr_t>> RefsOf(const Module& m, const std::string& text, std::string& why) {
    const std::vector<std::uintptr_t> found = Strings(m.mem, m.module, {text}).at(text);
    if (found.size() != 1) {
        why = "\"" + text + "\" is in the module " + std::to_string(found.size()) + " times";
        return std::nullopt;
    }
    return LeasOf(m.code, found[0]);
}

bool DirectCall(const Insn& i) { return OneByte(i.h, 0xE8); }

bool TestsRaxItself(const hde64s& h) {
    return h.rex_w && OneByte(h, 0x85) && h.modrm_mod == 3 && RegField(h) == kRax && RmField(h) == kRax;
}

bool JumpsIfZero(const hde64s& h) { return OneByte(h, 0x74) || TwoByte(h, 0x84); }

// `mov ecx, <size>` up to two instructions before a call, then the result
// null-checked and handed to a constructor: `test rax, rax; je; mov rcx, rax;
// call <constructor>`. The constructor, at the first call only.
std::optional<std::uintptr_t> AllocConstruct(const std::vector<Insn>& l) {
    for (std::size_t k = 1; k + 4 < l.size(); ++k) {
        if (!DirectCall(l[k])) continue;
        bool sized = false;
        for (std::size_t j = k >= 2 ? k - 2 : 0; j < k; ++j) sized = sized || (OneByte(l[j].h, 0xB9) && !HasRex(l[j].h));
        const auto mov = MovRegReg(l[k + 3].h);
        if (sized && TestsRaxItself(l[k + 1].h) && JumpsIfZero(l[k + 2].h) && mov && mov->first == kRcx &&
            mov->second == kRax && DirectCall(l[k + 4]))
            return RelTarget(l[k + 4]);
        return std::nullopt;
    }
    return std::nullopt;
}

// `lea rax, [rcx+d]; ret`, as d.
std::optional<std::int32_t> FieldGetter(const Module& m, std::uintptr_t fn) {
    const std::uint8_t* p = At(m.code, fn, 8);
    if (!p || p[0] != 0x48 || p[1] != 0x8D) return std::nullopt;
    if (p[2] == 0x41 && p[4] == 0xC3) return static_cast<std::int8_t>(p[3]);
    if (p[2] == 0x81 && p[7] == 0xC3) return I32(p + 3);
    return std::nullopt;
}

// The function holding `at`, listed, or nothing with `why` saying why not.
std::optional<std::vector<Insn>> Holding(const Module& m, std::uintptr_t at, const std::string& what, std::string& why) {
    const std::optional<std::vector<Insn>> fn = FunctionOf(m, at);
    if (!fn || fn->empty()) {
        why = what + " at RVA " + Hex(at - m.base()) +
              (fn ? " is in no function the unwind table knows" : " is in a function that does not decode");
        return std::nullopt;
    }
    return fn;
}

// Where `at` is in `body`, or nothing when no instruction of it starts there
// (a lea found in the bytes that the function's own decode does not see).
std::optional<std::size_t> IndexOf(const std::vector<Insn>& body, std::uintptr_t at) {
    for (std::size_t k = 0; k < body.size(); ++k)
        if (body[k].at == at) return k;
    return std::nullopt;
}

// The setter a light worn on the head hands each live light to, from the
// property handler naming `brightness`, and where the light component holds
// its entity, into `light`.
bool FindLightSetter(const Module& m, const std::string& brightness, HeadLight& light, std::string& why) {
    const auto brightnessRefs = RefsOf(m, brightness, why);
    if (!brightnessRefs) return false;
    if (brightnessRefs->size() != 1) {
        why = "\"" + brightness + "\" is taken " + std::to_string(brightnessRefs->size()) + " times";
        return false;
    }
    const std::uintptr_t ref = brightnessRefs->front();
    const std::optional<std::vector<Insn>> handler = Holding(m, ref, "\"" + brightness + "\"", why);
    if (!handler) return false;
    const std::vector<Insn>& body = *handler;
    if (!IndexOf(body, ref)) {
        why = "\"" + brightness + "\" is taken at RVA " + Hex(ref - m.base()) + ", inside an instruction of its function";
        return false;
    }
    std::optional<int> self;
    for (std::size_t k = 0; k < body.size() && k < 24 && !self; ++k)
        if (const auto mov = MovRegReg(body[k].h); mov && mov->second == kRcx) self = mov->first;
    if (!self) {
        why = "the function naming \"" + brightness + "\" keeps no copy of its this";
        return false;
    }

    // The property handler hands the brightness to the setter that takes each
    // live light, the first direct call after the name: the handler's this in
    // rcx and the brightness in xmm1.
    const std::optional<std::vector<Insn>> after = Line(m, ref, 64);
    if (!after) {
        why = "the code after \"" + brightness + "\" does not decode";
        return false;
    }
    std::optional<std::uintptr_t> call;
    bool floatGiven = false, thisGiven = false;
    for (const Insn& insn : *after) {
        const hde64s& h = insn.h;
        // A property getter called through its interface first leaves neither
        // the this nor the float in place.
        if (IndirectCall(h)) {
            floatGiven = thisGiven = false;
            continue;
        }
        if (DirectCall(insn)) {
            call = insn.at;
            if (floatGiven && thisGiven) light.capture = static_cast<std::uint32_t>(RelTarget(insn) - m.base());
            break;
        }
        if (h.p_rep == 0xF3 && TwoByte(h, 0x10) && RegField(h) == 1) floatGiven = true;
        if ((Writes(h) >> kRcx) & 1) {
            const auto mov = MovRegReg(h);
            thisGiven = mov && mov->first == kRcx && mov->second == *self;
        }
    }
    if (!call) {
        why = "no call follows \"" + brightness + "\" before the code leaves";
        return false;
    }
    if (!light.capture) {
        why = "the first direct call after \"" + brightness + "\", at RVA " + Hex(*call - m.base()) +
              ", is not handed the handler's this and a float";
        return false;
    }

    // The light's entity: the one pointer the handler loads off its this
    // before it names the brightness.
    std::set<std::int32_t> loads;
    for (const Insn& insn : body) {
        const std::optional<MemRef> src = BaseDisp(insn.h);
        if (insn.at < ref && insn.h.rex_w && OneByte(insn.h, 0x8B) && src && src->base == *self) loads.insert(src->disp);
    }
    if (loads.size() != 1 || *loads.begin() < 0) {
        why = std::to_string(loads.size()) + " pointers the " + brightness + " handler loads off its this" +
              (loads.size() == 1 ? ", at a negative offset" : "");
        return false;
    }
    light.entityOffset = static_cast<std::uint32_t>(*loads.begin());
    return true;
}

std::optional<std::uintptr_t> FindComponentVtable(const Module& m, const std::string& component, std::string& why) {
    // The component's vtable: the factory registered under the component's
    // name, handed in r8, after the name is taken, to the first call handed the
    // name in rdx, allocates the component and constructs it, and the
    // constructor stores it.
    const auto componentRefs = RefsOf(m, component, why);
    if (!componentRefs) return std::nullopt;
    std::set<std::uintptr_t> factories;
    for (const std::uintptr_t r : *componentRefs) {
        const std::optional<std::vector<Insn>> registers = Line(m, r, 32);
        if (!registers) {
            why = "the code after \"" + component + "\" at RVA " + Hex(r - m.base()) + " does not decode";
            return std::nullopt;
        }
        std::set<int> named{RegField(registers->front().h)};
        std::optional<std::uintptr_t> factory;
        for (std::size_t k = 1; k < registers->size() && !named.empty(); ++k) {
            const hde64s& h = (*registers)[k].h;
            if (DirectCall((*registers)[k]) || IndirectCall(h)) {
                if (named.count(kRdx)) {
                    if (factory) factories.insert(*factory);
                    break;
                }
                KillVolatile(named);
                factory.reset();
                continue;
            }
            const auto mov = MovRegReg(h);
            const bool copies = mov && named.count(mov->second);
            const auto at = RipTarget((*registers)[k]);
            EraseWritten(named, h);
            if ((Writes(h) >> kR8) & 1) factory.reset();
            if (copies) named.insert(mov->first);
            if (h.rex_w && OneByte(h, 0x8D) && RegField(h) == kR8 && at && In(m.module.writable, *at)) factory = *at;
        }
    }
    if (factories.size() != 1) {
        why = std::to_string(factories.size()) + " factories are registered under \"" + component + "\"";
        return std::nullopt;
    }
    const std::uintptr_t factoryVtable = m.mem.Ptr(*factories.begin());
    if (!In(m.module.readonly, factoryVtable)) {
        why = "the " + component + " factory holds no vtable in the module's constant data";
        return std::nullopt;
    }
    std::set<std::uintptr_t> ctors;
    for (int k = 0; k < 3; ++k) {
        const std::uintptr_t entry = m.mem.Ptr(factoryVtable + k * 8);
        const std::optional<std::vector<Insn>> line = Line(m, entry, 16);
        if (!line) {
            why = "the " + component + " factory's entry +" + Hex(k * 8) + " does not decode";
            return std::nullopt;
        }
        if (const auto ctor = AllocConstruct(*line)) ctors.insert(*ctor);
    }
    if (ctors.size() != 1) {
        why = std::to_string(ctors.size()) + " constructors the " + component + " factory's first entries allocate for";
        return std::nullopt;
    }
    const std::uintptr_t constructor = *ctors.begin();
    if (m.map.RootOf(constructor) != constructor) {
        why = "the " + component + " constructor at RVA " + Hex(constructor - m.base()) +
              " is not where a function the unwind table knows starts";
        return std::nullopt;
    }
    const std::optional<std::vector<Walked>> ctor = Walk(m.code, m.map.PartAt(constructor), EntryRegs());
    if (!ctor) {
        why = "the " + component + " constructor at RVA " + Hex(constructor - m.base()) + " does not decode";
        return std::nullopt;
    }
    // Stores of a vtable at offset 0 of the object the constructor was handed,
    // however it is held by then.
    std::set<std::uintptr_t> vtables;
    for (const Walked& w : *ctor) {
        const hde64s& h = w.insn.h;
        const std::optional<MemRef> to = BaseDisp(h);
        if (!h.rex_w || !OneByte(h, 0x89) || !to || to->disp != 0 || w.before[to->base] != ArgSym(kRcx)) continue;
        const Sym& stored = w.before[RegField(h)];
        if (stored.root == Sym::Root::Global && stored.step == Sym::Step::None &&
            In(m.module.readonly, static_cast<std::uintptr_t>(stored.of)))
            vtables.insert(static_cast<std::uintptr_t>(stored.of));
    }
    if (vtables.size() != 1) {
        why = std::to_string(vtables.size()) + " vtables the " + component + " constructor stores";
        return std::nullopt;
    }
    return *vtables.begin();
}

// IEntity::SetPosRotScale and the offset of the entity's position.
std::optional<std::pair<std::uintptr_t, std::int32_t>> FindPosRotScale(const Module& m, std::string& why) {
    // IEntity::SetPosRotScale: the entry after the getters of the position,
    // rotation and scale, which are every other entry, 12 and 16 bytes apart,
    // in the one vtable of the constant data holding such a run.
    std::set<std::pair<std::uintptr_t, std::int32_t>> setters;
    for (const cameraunlock::memory::Range& r : m.module.readonly) {
        std::vector<std::uint64_t> q((r.end - r.begin) / 8);
        if (q.size() < 6 || !m.mem.Read(r.begin, q.data(), q.size() * 8)) continue;
        for (std::size_t k = 0; k + 6 <= q.size(); ++k) {
            if (!m.module.InCode(q[k]) || !m.module.InCode(q[k + 2]) || !m.module.InCode(q[k + 4]) ||
                !m.module.InCode(q[k + 5]))
                continue;
            const std::optional<std::int32_t> pos = FieldGetter(m, q[k]);
            if (pos && FieldGetter(m, q[k + 2]) == *pos + 12 && FieldGetter(m, q[k + 4]) == *pos + 28)
                setters.insert({q[k + 5], *pos});
        }
    }
    if (setters.size() != 1 || setters.begin()->second < 0) {
        why = std::to_string(setters.size()) + " vtables hold getters of a position, rotation and scale 12 and 16 bytes apart" +
              (setters.size() == 1 ? ", at a negative offset" : "");
        return std::nullopt;
    }
    return *setters.begin();
}

}  // namespace

std::optional<HeadLight> FindHeadLight(const Module& m, const std::string& component, const std::string& brightness,
                                       std::string& why) {
    HeadLight light;
    if (!FindLightSetter(m, brightness, light, why)) return std::nullopt;
    const std::optional<std::uintptr_t> classVtable = FindComponentVtable(m, component, why);
    if (!classVtable) return std::nullopt;
    light.classVtable = static_cast<std::uint32_t>(*classVtable - m.base());
    const auto posRotScale = FindPosRotScale(m, why);
    if (!posRotScale) return std::nullopt;
    light.setPosRotScale = static_cast<std::uint32_t>(posRotScale->first - m.base());
    light.transform = static_cast<std::uint32_t>(posRotScale->second);
    return light;
}

std::optional<FlashReticle> FindFlashReticle(const Module& m, const std::string& function, const std::string& yVariable,
                                             std::string& why) {
    FlashReticle r;
    r.function = function;
    // Each call of the function by name: the HUD element fetched and checked
    // for null just before the name, and the call handed it just after, with
    // nothing between that writes rax.
    const auto refs = RefsOf(m, function, why);
    if (!refs) return std::nullopt;
    std::set<std::pair<std::uintptr_t, std::uintptr_t>> pairs;
    int places = 0;
    for (const std::uintptr_t ref : *refs) {
        const std::optional<std::vector<Insn>> listed = Holding(m, ref, "\"" + function + "\"", why);
        if (!listed) return std::nullopt;
        const std::vector<Insn>& body = *listed;
        const std::optional<std::size_t> k = IndexOf(body, ref);
        if (!k) {
            why = "\"" + function + "\" is taken at RVA " + Hex(ref - m.base()) + ", inside an instruction of its function";
            return std::nullopt;
        }
        ++places;
        std::uintptr_t element = 0, call = 0;
        std::size_t from = *k, to = *k;
        for (std::size_t j = *k + 1; j < body.size() && j < *k + 8; ++j) {
            const hde64s& h = body[j].h;
            if (DirectCall(body[j])) {
                const auto mov = MovRegReg(body[j - 1].h);
                if (mov && mov->first == kRcx && mov->second == kRax) {
                    call = RelTarget(body[j]);
                    to = j - 1;
                }
                break;
            }
            if (JumpTarget(body[j]) || IndirectCall(h) || EndsStraightLine(h)) break;
        }
        for (std::size_t j = *k; j-- > 2 && j + 8 > *k;) {
            const hde64s& h = body[j].h;
            if (JumpsIfZero(h)) {
                if (TestsRaxItself(body[j - 1].h) && DirectCall(body[j - 2])) {
                    element = RelTarget(body[j - 2]);
                    from = j + 1;
                }
                break;
            }
            if (JumpTarget(body[j]) || DirectCall(body[j]) || IndirectCall(h) || EndsStraightLine(h)) break;
        }
        for (std::size_t j = from; j < to; ++j)
            if ((Writes(body[j].h) >> kRax) & 1) element = 0;
        pairs.insert({element, call});
    }
    if (pairs.size() != 1 || !pairs.begin()->first || !pairs.begin()->second) {
        why = "the " + std::to_string(places) + " places " + function +
              " is named do not agree on one HUD element fetched before it and one call handed it after";
        return std::nullopt;
    }
    r.element = static_cast<std::uint32_t>(pairs.begin()->first - m.base());
    r.call = static_cast<std::uint32_t>(pairs.begin()->second - m.base());

    // The game's own height for it: the console variable's registration, the
    // first call after the name and an indirect one, is handed the address of
    // its field in r8 and the address of its change callback, which jumps on
    // to a handler that reads the field off the block a module global points
    // to.
    const auto yRefs = RefsOf(m, yVariable, why);
    if (!yRefs) return std::nullopt;
    std::vector<std::pair<std::set<std::int32_t>, std::set<std::uintptr_t>>> registrations;
    for (const std::uintptr_t ref : *yRefs) {
        const std::optional<std::vector<Insn>> listed = Holding(m, ref, "\"" + yVariable + "\"", why);
        if (!listed) return std::nullopt;
        const std::vector<Insn>& body = *listed;
        const std::optional<std::size_t> k = IndexOf(body, ref);
        if (!k) {
            why = "\"" + yVariable + "\" is taken at RVA " + Hex(ref - m.base()) + ", inside an instruction of its function";
            return std::nullopt;
        }
        std::size_t b = *k;
        while (b > 0 && *k - b < 16 && !DirectCall(body[b - 1]) && !IndirectCall(body[b - 1].h)) --b;
        std::size_t e = *k;
        while (e < body.size() && !DirectCall(body[e]) && !IndirectCall(body[e].h)) ++e;
        if (e == body.size() || DirectCall(body[e])) continue;
        std::set<std::int32_t> fields;
        std::set<std::uintptr_t> callbacks;
        for (std::size_t j = b; j < e; ++j) {
            const hde64s& h = body[j].h;
            if (!h.rex_w || !OneByte(h, 0x8D)) continue;
            if (const auto rip = RipTarget(body[j])) {
                if (m.module.InCode(*rip)) callbacks.insert(*rip);
                continue;
            }
            const std::optional<MemRef> src = BaseDisp(h);
            if (RegField(h) == kR8 && src && src->base != kRsp) fields.insert(src->disp);
        }
        if (!fields.empty()) registrations.push_back({fields, callbacks});
    }
    if (registrations.size() != 1 || registrations[0].first.size() != 1 || registrations[0].second.size() != 1 ||
        *registrations[0].first.begin() < 0) {
        why = std::to_string(registrations.size()) + " places " + yVariable +
              " is named hand a field's address in r8 to an indirect call, and the one must hand one field, at a "
              "positive offset, and one callback";
        return std::nullopt;
    }
    r.yOffset = static_cast<std::uint32_t>(*registrations[0].first.begin());
    const std::uintptr_t callback = *registrations[0].second.begin();
    const std::optional<std::vector<Insn>> called = Line(m, callback, 12);
    if (!called) {
        why = "the change callback of " + yVariable + " at RVA " + Hex(callback - m.base()) + " does not decode";
        return std::nullopt;
    }
    std::optional<std::uintptr_t> handler;
    if (OneByte(called->back().h, 0xE9)) handler = RelTarget(called->back());
    if (!handler || m.map.RootOf(*handler) != *handler) {
        why = "the change callback of " + yVariable + " at RVA " + Hex(callback - m.base()) +
              " does not jump on to a function";
        return std::nullopt;
    }
    const std::optional<std::vector<Insn>> handled = Listing(m.code, m.map, *handler);
    if (!handled) {
        why = "the handler of " + yVariable + " at RVA " + Hex(*handler - m.base()) + " does not decode";
        return std::nullopt;
    }
    const std::vector<Insn>& hb = *handled;
    std::set<std::uintptr_t> blocks;
    for (std::size_t k = 0; k < hb.size(); ++k) {
        const hde64s& h = hb[k].h;
        const auto global = RipTarget(hb[k]);
        if (!h.rex_w || !OneByte(h, 0x8B) || !global || !In(m.module.writable, *global)) continue;
        for (std::size_t j = k + 1; j < hb.size() && j <= k + 5; ++j) {
            const hde64s& g = hb[j].h;
            if (g.p_rep == 0xF3 && TwoByte(g, 0x10) && Is(BaseDisp(g), RegField(h), static_cast<std::int32_t>(r.yOffset))) {
                blocks.insert(*global);
                break;
            }
            if ((Writes(g) >> RegField(h)) & 1) break;
        }
    }
    if (blocks.size() != 1) {
        why = std::to_string(blocks.size()) + " module globals the handler of " + yVariable + " reads +" + Hex(r.yOffset) +
              " off";
        return std::nullopt;
    }
    r.yBlock = static_cast<std::uint32_t>(*blocks.begin() - m.base());
    return r;
}

namespace {

// The module global holding the object `fn`'s first vtable call is made on,
// when that call is the one at `slot` with the object as this.
std::optional<std::uintptr_t> FirstVcallOnGlobal(const Module& m, std::uintptr_t fn, std::uint32_t slot) {
    const std::vector<cameraunlock::memory::Range> parts = m.map.Parts(fn);
    if (parts.empty() || parts.front().begin != fn) return std::nullopt;
    const std::optional<std::vector<Walked>> walked = Walk(m.code, parts.front(), EntryRegs());
    if (!walked) return std::nullopt;
    for (const Walked& w : *walked) {
        if (!IndirectCall(w.insn.h)) continue;
        const std::optional<MemRef> at = BaseDisp(w.insn.h);
        if (!at || at->disp != static_cast<std::int32_t>(slot)) return std::nullopt;
        const Sym& self = w.before[kRcx];
        if (self.root != Sym::Root::GlobalLoad || self.step != Sym::Step::None || !(w.before[at->base] == self.At(0)))
            return std::nullopt;
        const std::uintptr_t global = static_cast<std::uintptr_t>(self.of);
        if (!In(m.module.writable, global)) return std::nullopt;
        return global;
    }
    return std::nullopt;
}

}  // namespace

std::optional<HudProjection> FindHudProjection(const Module& m, const std::vector<std::string>& classes,
                                               std::uint32_t getViewCameraSlot, std::string& why) {
    std::set<std::uintptr_t> functions;
    for (const std::string& name : classes) {
        const std::vector<std::uintptr_t> vtables = RttiVtables(m.mem, m.module, name, why);
        if (vtables.empty()) return std::nullopt;
        for (const std::uintptr_t vtable : vtables)
            for (const std::uintptr_t entry : VtableEntries(m.mem, m.module, vtable))
                if (m.map.RootOf(entry) == entry) functions.insert(entry);
    }
    std::map<std::pair<std::uintptr_t, std::uint32_t>, std::set<std::uintptr_t>> calls;
    for (const std::uintptr_t fn : functions) {
        for (const cameraunlock::memory::Range& part : m.map.Parts(fn)) {
            const std::optional<std::vector<Walked>> walked = Walk(m.code, part, part.begin == fn ? EntryRegs() : Regs{});
            if (!walked) {
                why = "the function at RVA " + Hex(fn - m.base()) + " of a [hud_projection] class does not decode";
                return std::nullopt;
            }
            for (const Walked& w : *walked) {
                const std::optional<MemRef> slot = BaseDisp(w.insn.h);
                if (!IndirectCall(w.insn.h) || !slot || slot->disp < 0 || slot->disp % 8) continue;
                const Sym& self = w.before[kRcx];
                if (self.root != Sym::Root::GlobalLoad || self.step != Sym::Step::None) continue;
                if (!(w.before[slot->base] == self.At(0))) continue;
                const std::uintptr_t global = static_cast<std::uintptr_t>(self.of);
                if (!In(m.module.writable, global)) continue;
                calls[{global, static_cast<std::uint32_t>(slot->disp)}].insert(w.insn.at + w.insn.h.len);
            }
        }
    }
    if (calls.empty()) {
        why = "the " + std::to_string(functions.size()) +
              " functions of the [hud_projection] classes make no vtable call on an object a module global holds";
        return std::nullopt;
    }

    std::vector<std::vector<std::uintptr_t>> vtables;
    for (const std::uintptr_t vtable : AllRttiVtables(m.mem, m.module))
        vtables.push_back(VtableEntries(m.mem, m.module, vtable));
    std::map<std::uintptr_t, std::optional<std::uintptr_t>> reads;
    std::vector<HudProjection> found;
    std::string skipped;
    for (const auto& [key, returns] : calls) {
        const auto& [renderer, slot] = key;
        std::set<std::uintptr_t> projectors, systems;
        for (const std::vector<std::uintptr_t>& entries : vtables) {
            if (entries.size() <= slot / 8) continue;
            const std::uintptr_t fn = entries[slot / 8];
            if (m.map.RootOf(fn) != fn) continue;
            auto [at, fresh] = reads.try_emplace(fn);
            if (fresh) at->second = FirstVcallOnGlobal(m, fn, getViewCameraSlot);
            if (at->second) {
                projectors.insert(fn);
                systems.insert(*at->second);
            }
        }
        if (projectors.empty()) continue;
        if (systems.size() != 1) {
            skipped += "; the functions at vtable +" + Hex(slot) + " read the view camera through " +
                       std::to_string(systems.size()) + " module globals";
            continue;
        }
        HudProjection h{static_cast<std::uint32_t>(renderer - m.base()), slot,
                        static_cast<std::uint32_t>(*systems.begin() - m.base()), {}, {}};
        for (const std::uintptr_t p : projectors) h.projectors.push_back(static_cast<std::uint32_t>(p - m.base()));
        for (const std::uintptr_t r : returns) h.returns.push_back(static_cast<std::uint32_t>(r - m.base()));
        found.push_back(std::move(h));
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " of the " + std::to_string(calls.size()) +
              " vtable calls on a global's object the [hud_projection] classes make reach a function that projects "
              "through the view camera" +
              skipped;
        return std::nullopt;
    }
    return std::move(found.front());
}

std::optional<std::uintptr_t> FindTrackedCall(const Module& m, const std::string& name, int callers, std::string& why) {
    const auto refs = RefsOf(m, name, why);
    if (!refs) return std::nullopt;
    std::set<std::uintptr_t> roots;
    for (const std::uintptr_t ref : *refs) {
        const std::optional<std::vector<Insn>> body = Holding(m, ref, "\"" + name + "\"", why);
        if (!body) return std::nullopt;
        if (!IndexOf(*body, ref)) {
            why = "\"" + name + "\" is taken at RVA " + Hex(ref - m.base()) + ", inside an instruction of its function";
            return std::nullopt;
        }
        roots.insert(m.map.RootOf(ref));
    }
    if (roots.size() != 1) {
        why = std::to_string(roots.size()) + " functions name " + name;
        return std::nullopt;
    }
    std::uintptr_t fn = *roots.begin();
    for (int level = 0; level < callers; ++level) {
        std::set<std::uintptr_t> from;
        for (const std::uintptr_t call : CallsTo(m.code, fn)) {
            if (!m.map.RootOf(call)) {
                why = "the function at RVA " + Hex(fn - m.base()) + " is called at RVA " + Hex(call - m.base()) +
                      ", in no function the unwind table knows";
                return std::nullopt;
            }
            from.insert(m.map.RootOf(call));
        }
        if (from.size() != 1) {
            why = "the function at RVA " + Hex(fn - m.base()) + " has " + std::to_string(from.size()) +
                  " callers, not the one";
            return std::nullopt;
        }
        fn = *from.begin();
    }
    return fn;
}

std::optional<std::uintptr_t> FindCleanCall(const Module& m, std::uintptr_t tracked, std::uint32_t getSlot,
                                            std::string& why) {
    const std::optional<std::vector<Insn>> listed = Listing(m.code, m.map, tracked);
    if (!listed) {
        why = "the tracked call at RVA " + Hex(tracked - m.base()) + " does not decode";
        return std::nullopt;
    }
    std::set<std::uintptr_t> readers;
    for (const Insn& insn : *listed) {
        if (!DirectCall(insn)) continue;
        const std::uintptr_t callee = RelTarget(insn);
        if (m.map.RootOf(callee) != callee) continue;
        const std::optional<std::vector<Insn>> calls = Listing(m.code, m.map, callee);
        if (!calls) {
            why = "the function at RVA " + Hex(callee - m.base()) + " the tracked call calls does not decode";
            return std::nullopt;
        }
        for (const Insn& c : *calls)
            if (const std::optional<MemRef> slot = BaseDisp(c.h);
                IndirectCall(c.h) && slot && slot->disp == static_cast<std::int32_t>(getSlot)) {
                readers.insert(callee);
                break;
            }
    }
    if (readers.size() != 1) {
        why = std::to_string(readers.size()) + " functions the tracked call at RVA " + Hex(tracked - m.base()) +
              " calls read the view camera";
        return std::nullopt;
    }
    return *readers.begin();
}

}  // namespace uht::cry
