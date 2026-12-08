// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_pass.h"

#include <algorithm>
#include <map>
#include <set>

#include "cry_profile.h"

namespace uht::cry {
namespace {

bool Chained(const Module& m, std::uintptr_t at) { return m.map.PartAt(at).begin != m.map.RootOf(at); }

// The registers a part starts with: the arguments when it is where a function
// starts, nothing known when it is a part branched into.
Regs PartEntry(const Module& m, std::uintptr_t at) { return Chained(m, at) ? Regs{} : EntryRegs(); }

// Code with no unwind entry, such as a thunk, cannot be walked from where its
// function starts. Whether it could hand a call at `site` a module global is
// read off the bytes before it, back to the code the unwind table covers or
// kLooseReach bytes: a lea of writable memory into any register.
bool LeasGlobalBefore(const Module& m, std::uintptr_t site) {
    constexpr std::uintptr_t kLooseReach = 0x40;
    constexpr std::uintptr_t kLea = 7;
    std::uintptr_t from = site;
    while (from > site - kLooseReach && !m.map.PartAt(from - 1).begin) --from;
    for (std::uintptr_t at = from; at + kLea <= site; ++at) {
        const std::uint8_t* b = At(m.code, at, kLea);
        // REX.W with or without REX.R, lea, ModRM [rip+disp32]
        if (b && (b[0] & 0xFB) == 0x48 && b[1] == 0x8D && (b[2] & 0xC7) == 0x05 &&
            In(m.module.writable, static_cast<std::uintptr_t>(static_cast<std::int64_t>(at + kLea) + I32(b + 3))))
            return true;
    }
    return false;
}

// Whether any part of the function at `root` takes the address of writable
// module memory; nothing, with `why` set, when the function does not decode.
std::optional<bool> TakesGlobal(const Module& m, std::uintptr_t root, std::string& why) {
    const std::optional<std::vector<Insn>> fn = Listing(m.code, m.map, root);
    if (!fn) {
        why = "the function at RVA " + Hex(root - m.base()) + " does not decode";
        return std::nullopt;
    }
    for (const Insn& insn : *fn)
        if (const std::optional<std::uintptr_t> to = RipTarget(insn);
            to && OneByte(insn.h, 0x8D) && In(m.module.writable, *to))
            return true;
    return false;
}

// Whether `h` works out the register it writes from that register's own value
// (an add, an and, a shift, an inc), so an address in it moves rather than
// being replaced. A register xored with or subtracted from itself is replaced.
bool Adjusts(const hde64s& h) {
    if (h.opcode < 0x40 && h.opcode != 0x0F && (h.opcode & 7) <= 5 && (h.opcode & 0x38) != 0x38) {
        const bool clears = (h.opcode & 0x38) == 0x28 || (h.opcode & 0x38) == 0x30;
        return !(clears && (h.opcode & 7) <= 3 && h.modrm_mod == 3 && RegField(h) == RmField(h));
    }
    if ((OneByte(h, 0x80) || OneByte(h, 0x81) || OneByte(h, 0x83)) && h.modrm_reg != 7) return true;
    if ((OneByte(h, 0xFE) || OneByte(h, 0xFF)) && h.modrm_reg <= 1) return true;
    if ((OneByte(h, 0xF6) || OneByte(h, 0xF7)) && (h.modrm_reg == 2 || h.modrm_reg == 3)) return true;
    if (OneByte(h, 0xC0) || OneByte(h, 0xC1) || (h.opcode >= 0xD0 && h.opcode <= 0xD3)) return true;
    return TwoByte(h, 0xAF) || TwoByte(h, 0xA4) || TwoByte(h, 0xA5) || TwoByte(h, 0xAC) || TwoByte(h, 0xAD);
}

Sym GlobalSym(std::uintptr_t at) { return {Sym::Root::Global, Sym::Step::None, static_cast<std::int64_t>(at), 0}; }

// Walk, with `why` set when the part does not decode.
std::optional<std::vector<Walked>> WalkPart(const Module& m, cameraunlock::memory::Range part, const Regs& entry, std::string& why) {
    std::optional<std::vector<Walked>> walked = Walk(m.code, part, entry);
    if (!walked) why = "the code at RVA " + Hex(part.begin - m.base()) + " does not decode";
    return walked;
}

// Whether a direct call, jump or branch lands on `at`: one with a rel32
// anywhere in the code, or a short one in reach of it. The bytes are scanned,
// so a match inside another instruction counts too.
bool BranchedOnto(const Module& m, std::uintptr_t at) {
    if (!CallsTo(m.code, at).empty()) return true;
    const auto lands = [at](std::uintptr_t next, std::int64_t rel) {
        return static_cast<std::uintptr_t>(static_cast<std::int64_t>(next) + rel) == at;
    };
    for (const Code& c : m.code)
        for (std::size_t i = 0; i + 6 <= c.range.end - c.range.begin; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            const std::uintptr_t here = c.range.begin + i;
            if (p[0] == 0x0F && (p[1] & 0xF0) == 0x80 && lands(here + 6, I32(p + 2))) return true;
            if ((p[0] == 0xEB || (p[0] & 0xF0) == 0x70) && lands(here + 2, static_cast<std::int8_t>(p[1]))) return true;
        }
    return false;
}

// The cull threads the call or jump at `site` hands on, `added` more along by
// the adjustor thunks between it and the prep. A site the unwind table knows is
// walked and has to be a call. One it does not know is taken only as one of the
// two leaves Prey reaches its prep through, and only when no direct branch lands
// on its jump: an adjustor thunk, `add rcx, imm; jmp`, with padding just before
// it and no table holding its address, whose direct reachers are followed in
// turn; or a tail jump straight after `mov rcx, [rip+global]`, the 3D engine's
// PrepareOcclusion, which sits in its vtable and is called through it.
bool CullThreadsAt(const Module& m, std::uintptr_t site, std::int32_t added, int thunks, const std::string& where,
                   std::set<std::pair<std::int64_t, std::int32_t>>& threads, std::string& why) {
    const std::string at = " at RVA " + Hex(site - m.base());
    const auto take = [&](const Sym& thread) {
        const bool offset = thread.step == Sym::Step::Add || (thread.step == Sym::Step::None && added != 0);
        if (thread.root != Sym::Root::GlobalLoad || !offset) {
            why = where + " is reached" + at + " other than by a call handing it a global's pointer plus an offset";
            return false;
        }
        threads.insert({thread.of, thread.disp + added});
        return true;
    };
    if (m.map.PartAt(site).begin) {
        const std::optional<std::vector<Walked>> calling = WalkPart(m, m.map.PartAt(site), PartEntry(m, site), why);
        if (!calling) return false;
        // CallsTo scans bytes: an E8 inside another instruction is no call.
        const auto w = std::find_if(calling->begin(), calling->end(), [&](const Walked& x) { return x.insn.at == site; });
        if (w == calling->end()) return true;
        if (!OneByte(w->insn.h, 0xE8)) {
            why = where + " is reached" + at + " other than by a call handing it a global's pointer plus an offset";
            return false;
        }
        return take(w->before[kRcx]);
    }
    const std::string loose = where + " is reached" + at + ", in no function the unwind table knows";
    const std::uint8_t* b = site >= 8 ? At(m.code, site - 8, 13) : nullptr;
    if (!b || b[8] != 0xE9) {
        why = loose + ", other than by a jump";
        return false;
    }
    if (BranchedOnto(m, site)) {
        why = loose + ", where a branch lands on the jump past what it loads into rcx";
        return false;
    }
    // mov rcx, [rip+disp32]
    if (b[1] == 0x48 && b[2] == 0x8B && b[3] == 0x0D) {
        const auto global = static_cast<std::uintptr_t>(static_cast<std::int64_t>(site) + I32(b + 4));
        return take({Sym::Root::GlobalLoad, Sym::Step::None, static_cast<std::int64_t>(global), 0});
    }
    // add rcx, imm32 or add rcx, imm8
    std::uintptr_t thunk = 0;
    std::int32_t adds = 0;
    if (b[1] == 0x48 && b[2] == 0x81 && b[3] == 0xC1) {
        thunk = site - 7;
        adds = I32(b + 4);
    } else if (b[4] == 0x48 && b[5] == 0x83 && b[6] == 0xC1) {
        thunk = site - 4;
        adds = static_cast<std::int8_t>(b[7]);
    }
    if (!thunk || b[thunk - (site - 8) - 1] != 0xCC) {
        why = loose + ", not as a thunk adding to rcx nor straight after loading rcx from a global";
        return false;
    }
    if (QwordsOf(m.mem, m.module, {thunk}).count(thunk)) {
        why = loose + ", a thunk at RVA " + Hex(thunk - m.base()) + " that a table holds, to be called with any rcx";
        return false;
    }
    if (thunks == 2) {
        why = loose + ", past two thunks";
        return false;
    }
    const std::vector<std::uintptr_t> reachers = CallsTo(m.code, thunk);
    if (reachers.empty()) {
        why = loose + ", a thunk at RVA " + Hex(thunk - m.base()) + " that nothing calls or jumps to directly";
        return false;
    }
    for (const std::uintptr_t r : reachers)
        if (!CullThreadsAt(m, r, added + adds, thunks + 1, where, threads, why)) return false;
    return true;
}

}  // namespace

std::uintptr_t CameraAssign(const Module& m, const Discovery& core) {
    return core.setViewCamera + 12 + I32(At(m.code, core.setViewCamera + 8, 4));
}

std::optional<std::uint32_t> CopiedCameraSize(const Module& m, const Discovery& core) {
    const std::uint8_t* const set = At(m.code, core.setViewCamera, 14);
    if (set[7] != 0x41 || set[8] != 0xB8 || set[13] != 0xE9) return std::nullopt;
    return U32(set + 9);
}

std::optional<std::uint32_t> FindCameraSize(const Module& m, std::uintptr_t assign, std::string& why) {
    constexpr std::uintptr_t kMaxBody = 0x2000;
    constexpr int kR9 = 9;
    std::set<int> self{kRcx};
    std::int64_t end = 0;
    int qwords = 0;
    std::vector<std::int32_t> leas;
    bool returned = false;
    std::uintptr_t furthest = 0;
    const std::string where = "CCamera::operator= at RVA " + Hex(assign - m.base());
    // The size is the end of the furthest field stored through this from the
    // start to the first ret no branch or jump passes, so anything that could
    // store elsewhere refuses. Stores through an address taken in the camera
    // (a copy loop) are not followed; that address must lie below the end.
    for (std::uintptr_t at = assign; at < assign + kMaxBody && !returned;) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn)) {
            why = where + " does not decode at RVA " + Hex(at - m.base());
            return std::nullopt;
        }
        at += insn.h.len;
        const hde64s& h = insn.h;
        const std::string here = " at RVA " + Hex(insn.at - m.base());
        if (OneByte(h, 0xC3) || OneByte(h, 0xC2)) {
            if (furthest >= at) {
                why = where + " branches to RVA " + Hex(furthest - m.base()) + ", past its first ret";
                return std::nullopt;
            }
            returned = true;
            continue;
        }
        if (OneByte(h, 0xFF) && (h.modrm_reg == 4 || h.modrm_reg == 5)) {
            why = where + " jumps through a register or memory" + here;
            return std::nullopt;
        }
        if (const std::optional<std::uintptr_t> target = JumpTarget(insn)) {
            if ((OneByte(h, 0xE9) || OneByte(h, 0xEB)) && *target < at) {
                why = where + " jumps back" + here;
                return std::nullopt;
            }
            if (*target < assign) {
                why = where + " branches to before its start" + here;
                return std::nullopt;
            }
            furthest = std::max(furthest, *target);
        }
        if (h.p_rep && (OneByte(h, 0xA4) || OneByte(h, 0xA5) || OneByte(h, 0xAA) || OneByte(h, 0xAB))) {
            why = where + " copies a block" + here;
            return std::nullopt;
        }
        if (OneByte(h, 0xE8) || IndirectCall(h)) {
            for (const int arg : {kRcx, kRdx, kR8, kR9})
                if (self.count(arg)) {
                    why = where + " hands the camera to a call" + here;
                    return std::nullopt;
                }
            KillVolatile(self);
            continue;
        }
        if (const auto mov = MovRegReg(h)) {
            if (self.count(mov->second)) self.insert(mov->first);
            else self.erase(mov->first);
            continue;
        }
        const std::optional<MemRef> mem = BaseDisp(h);
        if (!mem && (h.flags & F_MODRM) && h.modrm_mod != 3 && h.modrm_rm == 4) {
            const int base = h.sib_base | (h.rex_b << 3);
            const int index = h.sib_index | (h.rex_x << 3);
            const bool hasBase = !(h.modrm_mod == 0 && h.sib_base == 5);
            if ((hasBase && self.count(base)) || (index != 4 && self.count(index))) {
                why = where + " addresses the camera through an index" + here;
                return std::nullopt;
            }
        }
        const bool intoSelf = mem && self.count(mem->base);
        if (intoSelf && OneByte(h, 0x8D)) leas.push_back(mem->disp);
        if (intoSelf)
            if (const std::optional<std::int32_t> width = StoreWidth(h)) {
                end = std::max<std::int64_t>(end, std::int64_t{mem->disp} + *width);
                if (h.rex_w && OneByte(h, 0x89)) ++qwords;
                continue;
            }
        const bool adjusts = Adjusts(h) || (OneByte(h, 0x8D) && mem && mem->base == RegField(h));
        const std::uint32_t written = Writes(h);
        for (int r = 0; r < 16; ++r)
            if (((written >> r) & 1) && self.count(r)) {
                if (adjusts) {
                    why = where + " changes a register holding the camera's address" + here;
                    return std::nullopt;
                }
                self.erase(r);
            }
    }
    if (!returned) {
        why = where + " reaches no ret within " + Hex(kMaxBody) + " bytes";
        return std::nullopt;
    }
    if (!qwords) {
        why = where + " stores no 64-bit register into the camera";
        return std::nullopt;
    }
    for (const std::int32_t lea : leas)
        if (lea >= end) {
            why = where + " takes the address +" + Hex(lea) + ", past the last field it stores (+" + Hex(end) + ")";
            return std::nullopt;
        }
    const std::uint32_t size = static_cast<std::uint32_t>((end + 7) & ~std::int64_t{7});
    if (size > profile::kMaxCameraSize) {
        why = where + " stores up to +" + Hex(size) + ", more than a CCamera is";
        return std::nullopt;
    }
    return size;
}

std::optional<std::uintptr_t> FindPassInfo(const Module& m, const Discovery& core, std::string& why) {
    const Sym camera = ArgSym(kRcx).Plus(static_cast<std::int32_t>(core.viewCamera));
    const std::optional<std::vector<Walked>> render = WalkPart(m, m.map.PartAt(core.render), EntryRegs(), why);
    if (!render) return std::nullopt;
    std::vector<std::uintptr_t> targets;
    for (const Walked& w : *render)
        if (OneByte(w.insn.h, 0xE8) && w.before[kRdx] == camera && w.before[kRcx].root == Sym::Root::Stack &&
            w.before[kRcx].step == Sym::Step::None)
            targets.push_back(RelTarget(w.insn));
    if (targets.size() != 1) {
        why = std::to_string(targets.size()) + " calls in ISystem::Render's head part fill a stack slot from the view camera";
        return std::nullopt;
    }
    if (m.map.RootOf(targets.front()) != targets.front()) {
        why = "the call in ISystem::Render filling a stack slot from the view camera goes to RVA " +
              Hex(targets.front() - m.base()) + ", not where a function the unwind table knows starts";
        return std::nullopt;
    }
    return targets.front();
}

std::optional<std::int32_t> FindPassCameraField(const Module& m, std::uintptr_t builder, std::string& why) {
    std::set<std::uintptr_t> setters;
    const std::optional<std::vector<Walked>> built = WalkPart(m, m.map.PartAt(builder), EntryRegs(), why);
    if (!built) return std::nullopt;
    for (const Walked& w : *built)
        if (OneByte(w.insn.h, 0xE8) && w.before[kRcx] == ArgSym(kRcx) && w.before[kRdx] == ArgSym(kRdx))
            setters.insert(RelTarget(w.insn));
    if (setters.size() != 1) {
        why = std::to_string(setters.size()) + " functions the pass info builder hands its own pass info and camera";
        return std::nullopt;
    }
    bool called = false;
    std::set<std::int32_t> fields;
    const std::optional<std::vector<Walked>> setter = WalkPart(m, m.map.PartAt(*setters.begin()), EntryRegs(), why);
    if (!setter) return std::nullopt;
    for (const Walked& w : *setter) {
        const hde64s& h = w.insn.h;
        if (IndirectCall(h)) called = true;
        const std::optional<MemRef> to = BaseDisp(h);
        if (called && h.rex_w && OneByte(h, 0x89) && RegField(h) == kRax && to && w.before[to->base] == ArgSym(kRcx))
            fields.insert(to->disp);
    }
    if (fields.size() != 1) {
        why = std::to_string(fields.size()) + " pass info fields the camera setter at RVA " +
              Hex(*setters.begin() - m.base()) + " stores a call's result in";
        return std::nullopt;
    }
    return *fields.begin();
}

std::optional<std::uintptr_t> FindRenderingCamera(const Module& m, std::uintptr_t assign, std::int32_t field,
                                                  std::string& why) {
    const Sym passCamera = ArgSym(kRcx).At(field);
    std::set<std::uintptr_t> globals;
    for (const std::uintptr_t site : CallsTo(m.code, assign)) {
        const cameraunlock::memory::Range part = m.map.PartAt(site);
        if (!part.begin) {
            if (!LeasGlobalBefore(m, site)) continue;
            why = "CCamera::operator= is called at RVA " + Hex(site - m.base()) +
                  ", in no function the unwind table knows, where it could copy into a global";
            return std::nullopt;
        }
        // A part branched into starts with every register as its function left
        // it, which the walk marks as an argument. In a head part the walk
        // starts where the function does, so a global the function hands the
        // copy is one it takes the address of on the walk.
        const bool chained = Chained(m, site);
        Regs entry = EntryRegs();
        if (chained)
            for (int r = 0; r < 16; ++r) entry[r] = ArgSym(r);
        const std::optional<std::vector<Walked>> assigning = WalkPart(m, part, entry, why);
        if (!assigning) return std::nullopt;
        for (const Walked& w : *assigning) {
            if (w.insn.at != site) continue;
            const Sym& to = w.before[kRcx];
            const Sym& from = w.before[kRdx];
            if (chained) {
                // What the function left in rcx, or what the walk lost track
                // of after a jump, is a global only if the function takes one's
                // address somewhere. A value the part loaded or made is none.
                bool global = to.root == Sym::Root::Global;
                if (to.root == Sym::Root::Unknown || (to.root == Sym::Root::Arg && to.step != Sym::Step::Load)) {
                    const std::optional<bool> takes = TakesGlobal(m, m.map.RootOf(site), why);
                    if (!takes) return std::nullopt;
                    global = *takes;
                }
                if (global) {
                    why = "CCamera::operator= is called at RVA " + Hex(site - m.base()) +
                          ", in a part chained to a function, where it could copy into a global";
                    return std::nullopt;
                }
                break;
            }
            if (to.root != Sym::Root::Global || to.step != Sym::Step::None ||
                !In(m.module.writable, static_cast<std::uintptr_t>(to.of)))
                break;
            if (from == passCamera) {
                globals.insert(static_cast<std::uintptr_t>(to.of));
            } else if (from == ArgSym(kRcx)) {
                for (const std::uintptr_t caller : CallsTo(m.code, part.begin)) {
                    if (!m.map.PartAt(caller).begin || Chained(m, caller)) {
                        why = "the function at RVA " + Hex(part.begin - m.base()) + " filling the global at RVA " +
                              Hex(static_cast<std::uintptr_t>(to.of) - m.base()) + " from its argument is called at RVA " +
                              Hex(caller - m.base()) + ", outside the head part of a function the unwind table knows";
                        return std::nullopt;
                    }
                    const std::optional<std::vector<Walked>> calling = WalkPart(m, m.map.PartAt(caller), EntryRegs(), why);
                    if (!calling) return std::nullopt;
                    for (const Walked& c : *calling)
                        if (c.insn.at == caller && c.before[kRcx] == passCamera)
                            globals.insert(static_cast<std::uintptr_t>(to.of));
                }
            }
            break;
        }
    }
    if (globals.size() != 1) {
        why = std::to_string(globals.size()) + " module globals CCamera::operator= fills from a pass info's camera";
        return std::nullopt;
    }
    return *globals.begin();
}

std::optional<std::uintptr_t> FindCullPrep(const Module& m, std::int32_t field, std::string& why) {
    const char* kName = "RenderWorld";
    const auto names = Strings(m.mem, m.module, {kName});
    std::set<std::uintptr_t> worlds;
    for (const std::uintptr_t s : names.at(kName)) worlds.merge(FunctionsTaking(m.code, m.map, s));
    if (worlds.size() != 1) {
        why = std::to_string(worlds.size()) + " functions name themselves RenderWorld";
        return std::nullopt;
    }
    std::set<std::uintptr_t> callees;
    const std::optional<std::vector<Walked>> world = WalkPart(m, m.map.PartAt(*worlds.begin()), EntryRegs(), why);
    if (!world) return std::nullopt;
    for (const Walked& w : *world)
        if (OneByte(w.insn.h, 0xE8) && w.before[kRcx] == ArgSym(kRcx) && w.before[kR8] == ArgSym(kR8))
            callees.insert(RelTarget(w.insn));
    std::vector<std::uintptr_t> scenes;
    for (const std::uintptr_t callee : callees) {
        const std::optional<std::vector<Walked>> called = WalkPart(m, m.map.PartAt(callee), EntryRegs(), why);
        if (!called) return std::nullopt;
        for (const Walked& w : *called) {
            const hde64s& h = w.insn.h;
            if (OneByte(h, 0xE8) || IndirectCall(h)) break;
            const std::optional<MemRef> src = BaseDisp(h);
            if (h.rex_w && OneByte(h, 0x8B) && src && src->disp == field && w.before[src->base] == ArgSym(kR8)) {
                scenes.push_back(callee);
                break;
            }
        }
    }
    if (scenes.size() != 1) {
        why = std::to_string(scenes.size()) + " functions RenderWorld hands its pass info read the pass's camera first";
        return std::nullopt;
    }
    const std::uintptr_t scene = scenes.front();
    const cameraunlock::memory::Range head = m.map.PartAt(scene);
    const Sym camera = ArgSym(kR8).At(field);
    std::set<std::uintptr_t> preps;
    const auto consider = [&](const Walked& w) {
        const Sym& buffer = w.before[kRcx];
        if (OneByte(w.insn.h, 0xE8) && buffer.root == Sym::Root::GlobalLoad && buffer.step == Sym::Step::Add &&
            w.before[kRdx] == camera)
            preps.insert(RelTarget(w.insn));
    };
    std::map<std::uintptr_t, Regs> into;
    const std::optional<std::vector<Walked>> headWalk = WalkPart(m, head, EntryRegs(), why);
    if (!headWalk) return std::nullopt;
    for (const Walked& w : *headWalk) {
        consider(w);
        const std::optional<std::uintptr_t> target = JumpTarget(w.insn);
        if (!target || head.Contains(*target) || m.map.RootOf(*target) != scene) continue;
        const std::uintptr_t part = m.map.PartAt(*target).begin;
        if (into.count(part)) continue;
        Regs kept{};
        for (const int r : {3, 5, 6, 7, 12, 13, 14, 15}) kept[r] = w.before[r];
        into[part] = kept;
    }
    for (const cameraunlock::memory::Range& part : m.map.Parts(scene)) {
        if (part.begin == head.begin) continue;
        const auto entry = into.find(part.begin);
        const std::optional<std::vector<Walked>> rest =
            WalkPart(m, part, entry == into.end() ? Regs{} : entry->second, why);
        if (!rest) return std::nullopt;
        for (const Walked& w : *rest) consider(w);
    }
    if (preps.size() != 1) {
        why = std::to_string(preps.size()) + " functions RenderScene at RVA " + Hex(scene - m.base()) +
              " hands a cull buffer global and the pass's camera";
        return std::nullopt;
    }
    if (m.map.RootOf(*preps.begin()) != *preps.begin()) {
        why = "the occlusion prep RenderScene calls, at RVA " + Hex(*preps.begin() - m.base()) +
              ", is not where a function the unwind table knows starts";
        return std::nullopt;
    }
    return *preps.begin();
}

std::optional<std::uintptr_t> FindOcclusionPrep(const Module& m, std::string& why) {
    const char* kName = "PrepareOcclusion";
    const auto names = Strings(m.mem, m.module, {kName});
    std::set<std::uintptr_t> preps;
    for (const std::uintptr_t s : names.at(kName))
        for (const std::uintptr_t lea : LeasOf(m.code, s)) {
            const std::uintptr_t root = m.map.RootOf(lea);
            if (!root) {
                why = "\"PrepareOcclusion\" is taken at RVA " + Hex(lea - m.base()) + ", in no function the unwind table knows";
                return std::nullopt;
            }
            preps.insert(root);
        }
    if (preps.size() != 1) {
        why = std::to_string(preps.size()) + " functions name the job PrepareOcclusion";
        return std::nullopt;
    }
    const std::uintptr_t prep = *preps.begin();
    const std::string where = "the function naming PrepareOcclusion at RVA " + Hex(prep - m.base());
    // Every call hands it the same cull thread: a module global's pointer plus
    // an offset. Which camera each hands it is left to the detour, which acts
    // only on the view camera.
    std::set<std::pair<std::int64_t, std::int32_t>> threads;
    for (const std::uintptr_t site : CallsTo(m.code, prep))
        if (!CullThreadsAt(m, site, 0, 0, where, threads, why)) return std::nullopt;
    if (threads.empty()) {
        why = where + " is never called directly";
        return std::nullopt;
    }
    if (threads.size() != 1) {
        why = "the calls to " + where + " hand it " + std::to_string(threads.size()) + " different cull threads";
        return std::nullopt;
    }
    return prep;
}

namespace {

// Where a console variable is kept: registering it hands its name and, in the
// next argument register, the address of the field it is kept in, a field of
// the registration's this.
struct CVarField {
    std::uintptr_t registration = 0;
    std::int32_t offset = 0;
};

std::optional<CVarField> RegisteredField(const Module& m, const std::string& name, const std::vector<std::uintptr_t>& found,
                                         std::string& why) {
    const std::vector<std::uintptr_t> refs = found.size() == 1 ? LeasOf(m.code, found[0]) : std::vector<std::uintptr_t>{};
    if (refs.size() != 1) {
        why = "the console variable " + name + " is named " + std::to_string(found.size()) + " times and taken " +
              std::to_string(refs.size()) + " times";
        return std::nullopt;
    }
    const std::uintptr_t root = m.map.RootOf(refs[0]);
    constexpr int kR9 = 9;
    constexpr int kArgs[] = {kRcx, kRdx, kR8, kR9};
    const std::optional<std::vector<Walked>> registers = WalkPart(m, m.map.PartAt(root), EntryRegs(), why);
    if (!registers) return std::nullopt;
    for (const Walked& w : *registers) {
        if (w.insn.at <= refs[0] || !(OneByte(w.insn.h, 0xE8) || IndirectCall(w.insn.h))) continue;
        std::vector<int> held;
        for (int k = 0; k < 4; ++k)
            if (w.before[kArgs[k]] == GlobalSym(found[0])) held.push_back(k);
        if (held.size() == 1 && held[0] < 3) {
            const Sym& next = w.before[kArgs[held[0] + 1]];
            if (next.root == Sym::Root::Arg && next.of == kRcx && next.step == Sym::Step::Add)
                return CVarField{root, next.disp};
        }
        break;
    }
    why = "the call after " + name + " is taken does not hand it with a field of its registration's this";
    return std::nullopt;
}

// The struct a registration's fields are of: the module global every caller
// of the registration hands it.
std::optional<std::uintptr_t> RegisteredStruct(const Module& m, std::uintptr_t registration, const std::string& widthName,
                                               std::string& why) {
    std::set<std::pair<Sym::Root, std::int64_t>> structs;
    bool plain = true;
    for (const std::uintptr_t site : CallsTo(m.code, registration)) {
        if (!m.map.PartAt(site).begin) {
            why = "the registration of " + widthName + " is called at RVA " + Hex(site - m.base()) +
                  ", in no function the unwind table knows";
            return std::nullopt;
        }
        const std::optional<std::vector<Walked>> calling = WalkPart(m, m.map.PartAt(site), PartEntry(m, site), why);
        if (!calling) return std::nullopt;
        for (const Walked& w : *calling)
            if (w.insn.at == site) {
                plain = plain && w.before[kRcx].step == Sym::Step::None;
                structs.insert({w.before[kRcx].root, w.before[kRcx].of});
            }
    }
    if (structs.size() != 1 || !plain || structs.begin()->first != Sym::Root::Global) {
        why = "the registration of " + widthName + " is not handed one module global by every caller";
        return std::nullopt;
    }
    return static_cast<std::uintptr_t>(structs.begin()->second);
}

// From the one place the width is read, the box offsets the two are stored
// at: two boxes of four floats, kept on the interactor in rcx.
std::optional<std::vector<std::int32_t>> BoxOffsets(const Module& m, std::uintptr_t widthAt, std::uintptr_t heightAt,
                                                    const std::string& widthName, std::string& why) {
    const std::vector<Insn> reads = RipRefs(m.code, widthAt);
    if (reads.size() != 1 || !(reads[0].h.p_rep == 0xF3 && TwoByte(reads[0].h, 0x10))) {
        why = std::to_string(reads.size()) + " instructions read " + widthName + ", and the box is set from one movss";
        return std::nullopt;
    }
    std::set<std::uintptr_t> seen;
    std::vector<std::int32_t> boxes;
    for (std::uintptr_t at = reads[0].at; at < reads[0].at + 0x400 && boxes.size() < 8;) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn)) {
            why = "the code reading " + widthName + " does not decode at RVA " + Hex(at - m.base());
            return std::nullopt;
        }
        at += insn.h.len;
        const hde64s& h = insn.h;
        if (OneByte(h, 0xC3) || OneByte(h, 0xC2) || OneByte(h, 0xE9) || OneByte(h, 0xEB) ||
            (OneByte(h, 0xFF) && (h.modrm_reg == 4 || h.modrm_reg == 5)) || ((Writes(h) >> kRcx) & 1))
            break;
        if (h.p_rep == 0xF3 && (TwoByte(h, 0x10) || TwoByte(h, 0x59)))
            if (const auto rip = RipTarget(insn); rip && (*rip == widthAt || *rip == heightAt)) seen.insert(*rip);
        const std::optional<MemRef> to = BaseDisp(h);
        if (seen.size() == 2 && h.p_rep == 0xF3 && TwoByte(h, 0x11) && to && to->base == kRcx) boxes.push_back(to->disp);
    }
    if (boxes.size() != 8) {
        why = "the code reading " + widthName + " stores " + std::to_string(boxes.size()) +
              " floats on the interactor after reading both variables, not two boxes of four";
        return std::nullopt;
    }
    return boxes;
}

// The test: the one function that loads each box off its this in one run of
// four. It calls ProjectToScreen, so it is no leaf and the unwind table knows
// it; loads outside any function it knows are not it.
std::optional<std::uintptr_t> BoxTest(const Module& m, const std::vector<std::int32_t>& boxes, std::string& why) {
    std::vector<std::int32_t> boxA(boxes.begin(), boxes.begin() + 4), boxB(boxes.begin() + 4, boxes.end());
    std::sort(boxA.begin(), boxA.end());
    std::sort(boxB.begin(), boxB.end());
    const std::set<std::int32_t> all(boxes.begin(), boxes.end());

    std::set<std::uintptr_t> parts;
    for (const Code& c : m.code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 4 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0xF3) continue;
            const std::size_t op = (p[1] & 0xF0) == 0x40 ? 2 : 1;
            if (p[op] != 0x0F || p[op + 1] != 0x10) continue;
            Insn insn;
            const std::uintptr_t at = c.range.begin + i;
            const std::optional<MemRef> src = Decode(p, at, insn) ? BaseDisp(insn.h) : std::nullopt;
            if (src && all.count(src->disp))
                if (const std::uintptr_t part = m.map.PartAt(at).begin) parts.insert(part);
        }
    }
    std::vector<std::uintptr_t> tests;
    for (const std::uintptr_t part : parts) {
        const std::optional<std::vector<Walked>> listed = WalkPart(m, m.map.PartAt(part), PartEntry(m, part), why);
        if (!listed) return std::nullopt;
        const std::vector<Walked>& walked = *listed;
        const auto load = [&](std::size_t k) -> std::optional<std::int32_t> {
            const hde64s& h = walked[k].insn.h;
            const std::optional<MemRef> src = BaseDisp(h);
            if (h.p_rep == 0xF3 && TwoByte(h, 0x10) && src && walked[k].before[src->base] == ArgSym(kRcx)) return src->disp;
            return std::nullopt;
        };
        bool a = false, b = false;
        for (std::size_t k = 0; k < walked.size();) {
            std::vector<std::int32_t> run;
            while (k < walked.size())
                if (const auto d = load(k)) {
                    run.push_back(*d);
                    ++k;
                } else {
                    break;
                }
            if (run.empty()) {
                ++k;
                continue;
            }
            std::sort(run.begin(), run.end());
            a = a || run == boxA;
            b = b || run == boxB;
        }
        if (a && b) tests.push_back(part);
    }
    if (tests.size() != 1 || Chained(m, tests[0])) {
        why = std::to_string(tests.size()) + " functions load both magnetism boxes off the interactor";
        return std::nullopt;
    }
    return tests[0];
}

}  // namespace

std::optional<std::uintptr_t> FindMagnetismTest(const Module& m, const std::string& widthName,
                                                const std::string& heightName, std::string& why) {
    const auto names = Strings(m.mem, m.module, {widthName, heightName});
    const std::optional<CVarField> width = RegisteredField(m, widthName, names.at(widthName), why);
    if (!width) return std::nullopt;
    const std::optional<CVarField> height = RegisteredField(m, heightName, names.at(heightName), why);
    if (!height) return std::nullopt;
    if (width->registration != height->registration) {
        why = widthName + " and " + heightName + " are registered by different functions";
        return std::nullopt;
    }
    const std::optional<std::uintptr_t> base = RegisteredStruct(m, width->registration, widthName, why);
    if (!base) return std::nullopt;
    const std::optional<std::vector<std::int32_t>> boxes =
        BoxOffsets(m, *base + width->offset, *base + height->offset, widthName, why);
    if (!boxes) return std::nullopt;
    return BoxTest(m, *boxes, why);
}

}  // namespace uht::cry
