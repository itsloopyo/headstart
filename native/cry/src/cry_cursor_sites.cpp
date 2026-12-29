// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_cursor_sites.h"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace uht::cry {
namespace {

struct CursorSite {
    std::uintptr_t lea = 0;     // the element name handed in
    std::uintptr_t call = 0;    // the call to the setter
    std::uintptr_t setter = 0;
    std::uintptr_t returnTo = 0;
    std::optional<std::uint32_t> mode;  // the constant handed in r9d, when it is one
    std::string element;                // empty where more than one is handed in
};

bool IndirectJump(const hde64s& h) { return OneByte(h, 0xFF) && (h.modrm_reg == 4 || h.modrm_reg == 5); }

// From each `lea rdx, "<element>"`, every path on from it: the first indirect
// call on a path is the HUD's element lookup, and the first direct call handed
// its result in rdx is the cursor setter. A ret or int3, a direct call before
// the lookup, a call that leaves no register holding its result, or the side
// of a branch taken when that result is null (`test r, r` on a register
// holding it, then je or jne) ends a path with no site. The mode is a constant
// only when every path to the call holding the lookup's result sets the same
// one (`mov r9d, imm32` or `xor r9d, r9d`) after its last call, nothing in the
// function holding the call jumps to between there and the call, and the
// function makes no indirect jump, which could land anywhere. Bytes a path
// cannot decode, a jump back or through a register, a path that leaves the
// function holding the name or runs on kWalk bytes past it, or a jump from off
// the walk to between the name and a call it finds, which would hand that call
// another element, refuse them all, as a crosshair call could lie past them.
std::optional<std::vector<CursorSite>> CursorSites(const Module& m, const std::vector<std::string>& elements,
                                                   std::string& why) {
    constexpr int kR9 = 9;
    constexpr std::uintptr_t kWalk = 0x200;
    // Where a path stands, but for its address.
    struct State {
        bool looked = false;
        std::set<int> holders;
        std::optional<std::uint32_t> mode;
        std::uintptr_t modeAt = 0;
        // Whether the instruction before tested a holder for null.
        bool tested = false;
        bool operator<(const State& o) const {
            return std::tie(looked, holders, mode, modeAt, tested) < std::tie(o.looked, o.holders, o.mode, o.modeAt, o.tested);
        }
    };
    std::set<std::uintptr_t> names;
    std::map<std::uintptr_t, std::string> called;
    for (const auto& [name, found] : Strings(m.mem, m.module, elements))
        for (const std::uintptr_t at : found) names.insert(at), called[at] = name;
    std::map<std::uintptr_t, CursorSite> sites;
    for (const auto& [name, refs] : LeasOf(m.code, names))
        for (const std::uintptr_t ref : refs) {
            const std::uint8_t* p = At(m.code, ref, 3);
            if (p[0] != 0x48 || ((p[2] >> 3) & 7) != kRdx) continue;
            const std::string from = "the walk from the element name taken at RVA " + Hex(ref - m.base());
            const std::uintptr_t function = m.map.RootOf(ref);
            if (!function) {
                why = from + " starts in no function the unwind table knows";
                return std::nullopt;
            }
            // Every jump goes forward, so taking the lowest address next
            // reaches each instruction once, with every state a path brings it,
            // and every instruction of the walk before it has been seen.
            std::map<std::uintptr_t, std::set<State>> paths{{ref, {State{}}}};
            std::set<std::uintptr_t> walked;
            while (!paths.empty()) {
                const std::uintptr_t at = paths.begin()->first;
                const std::set<State> states = std::move(paths.begin()->second);
                paths.erase(paths.begin());
                walked.insert(at);
                if (at >= ref + kWalk) {
                    why = from + " finds no setter call within " + Hex(kWalk) + " bytes";
                    return std::nullopt;
                }
                if (m.map.RootOf(at) != function) {
                    why = from + " leaves its function at RVA " + Hex(at - m.base());
                    return std::nullopt;
                }
                Insn insn;
                if (!Decode(At(m.code, at, 16), at, insn)) {
                    why = from + " does not decode at RVA " + Hex(at - m.base());
                    return std::nullopt;
                }
                const hde64s& h = insn.h;
                const std::uintptr_t next = at + h.len;
                if (OneByte(h, 0xC3) || OneByte(h, 0xC2) || OneByte(h, 0xCC)) continue;
                const std::optional<std::uintptr_t> target = JumpTarget(insn);
                if (IndirectJump(h) || (target && *target <= at)) {
                    why = from + " reaches a jump " + (target ? "back" : "through a register") + " at RVA " +
                          Hex(at - m.base());
                    return std::nullopt;
                }
                const bool direct = OneByte(h, 0xE8);
                const bool setsMode = OneByte(h, 0xB8 + (kR9 & 7)) && h.rex_b && !h.rex_w && !h.p_66;
                const bool zeroesMode = (OneByte(h, 0x31) || OneByte(h, 0x33)) && h.modrm_mod == 3 && !h.p_66 &&
                                        RegField(h) == kR9 && RmField(h) == kR9;
                const bool ifNull = OneByte(h, 0x74) || TwoByte(h, 0x84);
                const bool ifNotNull = OneByte(h, 0x75) || TwoByte(h, 0x85);
                const bool testsSelf = h.rex_w && OneByte(h, 0x85) && h.modrm_mod == 3 && RegField(h) == RmField(h);
                for (State s : states) {
                    if (direct || IndirectCall(h)) {
                        if (s.looked && direct && s.holders.count(kRdx)) {
                            std::optional<std::uint32_t> mode = s.mode;
                            const std::optional<std::vector<Insn>> fn = FunctionOf(m, at);
                            if (!fn) {
                                why = "the function holding the cursor setter call at RVA " + Hex(at - m.base()) +
                                      " does not decode";
                                return std::nullopt;
                            }
                            for (const Insn& other : *fn) {
                                const std::optional<std::uintptr_t> to = JumpTarget(other);
                                if (to && *to > ref && *to <= at && !walked.count(other.at)) {
                                    why = "the cursor setter call at RVA " + Hex(at - m.base()) + " is jumped towards from RVA " +
                                          Hex(other.at - m.base()) + ", off " + from;
                                    return std::nullopt;
                                }
                                if (IndirectJump(other.h) || (to && *to > s.modeAt && *to <= at)) mode.reset();
                            }
                            const auto [site, first] = sites.try_emplace(at, CursorSite{ref, at, RelTarget(insn), next, mode, called.at(name)});
                            if (!first && site->second.mode != mode) site->second.mode.reset();
                            if (site->second.element != called.at(name)) site->second.element.clear();
                            continue;
                        }
                        s.mode.reset();
                        s.tested = false;
                        if (!s.looked) {
                            if (direct) continue;
                            s.looked = true;
                            s.holders = {kRax};
                        } else {
                            KillVolatile(s.holders);
                            if (s.holders.empty()) continue;
                        }
                        paths[next].insert(std::move(s));
                        continue;
                    }
                    if (setsMode || zeroesMode) {
                        s.mode = setsMode ? h.imm.imm32 : 0;
                        s.modeAt = at;
                    } else if ((Writes(h) >> kR9) & 1) {
                        s.mode.reset();
                    }
                    const bool nullTested = s.tested;
                    s.tested = s.looked && testsSelf && s.holders.count(RegField(h));
                    if (s.looked) {
                        if (const auto mov = MovRegReg(h)) {
                            if (s.holders.count(mov->second)) s.holders.insert(mov->first);
                            else s.holders.erase(mov->first);
                        } else {
                            EraseWritten(s.holders, h);
                        }
                    }
                    if (target && !(nullTested && ifNull)) paths[*target].insert(s);
                    if (!OneByte(h, 0xE9) && !OneByte(h, 0xEB) && !(nullTested && ifNotNull)) paths[next].insert(std::move(s));
                }
            }
        }
    std::vector<CursorSite> out;
    for (const auto& [call, site] : sites) out.push_back(site);
    return out;
}

struct HudSpace {
    std::uintptr_t renderer = 0;
    std::uint32_t width = 0, height = 0;
    bool operator<(const HudSpace& o) const {
        return std::tie(renderer, width, height) < std::tie(o.renderer, o.width, o.height);
    }
};

// The xmm register an SSE form (0F xx) writes: the reg field for most, the
// r/m field for a store between registers and a shift by a constant, and none
// for a store into memory, a compare into the flags or a move into a general
// register.
std::optional<int> WrittenXmm(const hde64s& h) {
    if (!(h.flags & F_MODRM)) return std::nullopt;
    const std::uint8_t o = h.opcode2;
    if (o == 0x11 || o == 0x29 || o == 0x7F || (o == 0xD6 && h.p_66) || (o >= 0x71 && o <= 0x73))
        return h.modrm_mod == 3 ? std::optional<int>(RmField(h)) : std::nullopt;
    if (o == 0x13 || o == 0xE7 || o == 0xF7 || o == 0xC5 || o == 0xD7 || (o == 0x7E && h.p_rep != 0xF3))
        return std::nullopt;
    if ((o >= 0x10 && o <= 0x16) || (o >= 0x28 && o <= 0x2A) || (o >= 0x51 && o <= 0x7F) || o == 0xC2 ||
        (o >= 0xC4 && o <= 0xC6) || o >= 0xD0)
        return RegField(h);
    return std::nullopt;
}

// Whether an instruction with a memory operand leaves the memory as it was:
// loads, compares and tests, a calculation into a register, a call or push
// through it, the long nop and the prefetches.
bool ReadsMemoryOnly(const hde64s& h) {
    if (h.opcode == 0x0F) {
        const std::uint8_t o = h.opcode2;
        if (o == 0x7E) return h.p_rep == 0xF3;
        return o == 0x0D || o == 0x10 || o == 0x12 || o == 0x16 || o == 0x18 || o == 0x1F || o == 0x28 || o == 0x2A ||
               o == 0x2C || o == 0x2D || o == 0x2E || o == 0x2F || (o >= 0x40 && o <= 0x4F) || (o >= 0x51 && o <= 0x70) ||
               o == 0xAF || o == 0xB6 || o == 0xB7 || o == 0xBE || o == 0xBF;
    }
    const std::uint8_t o = h.opcode;
    if (o < 0x40) return (o & 7) == 2 || (o & 7) == 3 || o == 0x38 || o == 0x39;
    if (o == 0x80 || o == 0x81 || o == 0x83) return h.modrm_reg == 7;
    if (o == 0xF6 || o == 0xF7) return h.modrm_reg <= 1 || h.modrm_reg >= 4;
    if (o == 0xFF) return h.modrm_reg == 2 || h.modrm_reg == 6;
    return o == 0x63 || o == 0x69 || o == 0x6B || o == 0x84 || o == 0x85 || o == 0x8A || o == 0x8B;
}

// Whether an instruction may write memory: through a ModRM operand it does not
// only read, or as a string or moffs store or maskmovq does, through no ModRM
// operand at all. A push or call writes below rsp and moves it, which is
// handled as a move of rsp.
bool WritesMemory(const hde64s& h) {
    const std::uint8_t o = h.opcode;
    if (o == 0xA2 || o == 0xA3 || o == 0xA4 || o == 0xA5 || o == 0xAA || o == 0xAB || TwoByte(h, 0xF7)) return true;
    return (h.flags & F_MODRM) && h.modrm_mod != 3 && !OneByte(h, 0x8D) && !ReadsMemoryOnly(h);
}

// Where a site hands the setter screen centre: the renderer global's width
// and height getters, each result moved into an xmm register, converted to a
// float in place, multiplied by a constant 0.5 and stored into the pair r8
// points at, width first, all read from the element name up to the setter
// call. A register anything else writes no longer holds a getter's result. A
// store to [rsp+disp] of a known width overwrites the slots it covers; any
// call, any other write to memory that is not RIP-relative (it could be
// through a pointer to the stack) and any move of rsp forget them all. That
// reading runs straight, so none comes from a site reached past a jump, or a
// branch landing, between the name and the call.
std::optional<HudSpace> CentreSpace(const Module& m, const CursorSite& site) {
    struct Got {
        std::uintptr_t renderer;
        std::uint32_t slot;
    };
    enum class Stage { Int, Float, Half };
    struct Lane {
        Got got;
        Stage stage;
    };
    std::map<int, std::uintptr_t> global, vtable;
    std::optional<Got> eax;
    std::map<int, Lane> xmm;
    std::map<std::int32_t, Got> stack;
    std::optional<std::int32_t> pair;
    const auto half = [&](const Insn& insn) {
        float f = 0;
        const std::optional<std::uintptr_t> at = RipTarget(insn);
        return at && m.mem.Read(*at, &f, sizeof(f)) && f == 0.5f;
    };
    for (std::uintptr_t at = site.lea; at < site.call;) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn)) return std::nullopt;
        at += insn.h.len;
        const hde64s& h = insn.h;
        if (const std::optional<std::uintptr_t> to = JumpTarget(insn);
            OneByte(h, 0xE9) || OneByte(h, 0xEB) || (to && *to > site.lea && *to <= site.call))
            return std::nullopt;
        if (OneByte(h, 0xE8) || IndirectCall(h)) {
            eax.reset();
            if (const std::optional<MemRef> slot = BaseDisp(h);
                IndirectCall(h) && slot && slot->disp >= 0 && slot->disp % 8 == 0 && vtable.count(slot->base))
                eax = Got{vtable[slot->base], static_cast<std::uint32_t>(slot->disp)};
            KillVolatile(global);
            KillVolatile(vtable);
            for (int r = 0; r <= 5; ++r) xmm.erase(r);
            stack.clear();
            continue;
        }
        std::optional<std::pair<std::int32_t, Got>> stored;
        if (h.opcode == 0x0F) {
            const int reg = RegField(h);
            const auto lane = xmm.find(reg);
            if (TwoByte(h, 0x6E) && h.p_66 && h.modrm_mod == 3 && RmField(h) == kRax) {
                if (eax) xmm[reg] = {*eax, Stage::Int};
                else xmm.erase(reg);
            } else if (TwoByte(h, 0x5B) && !h.p_66 && !h.p_rep && h.modrm_mod == 3 && RmField(h) == reg &&
                       lane != xmm.end() && lane->second.stage == Stage::Int) {
                lane->second.stage = Stage::Float;
            } else if (TwoByte(h, 0x59) && h.p_rep == 0xF3 && lane != xmm.end() && lane->second.stage == Stage::Float &&
                       half(insn)) {
                lane->second.stage = Stage::Half;
            } else if (TwoByte(h, 0x11) && h.p_rep == 0xF3 && h.modrm_mod != 3) {
                if (const std::optional<MemRef> to = BaseDisp(h);
                    to && to->base == kRsp && lane != xmm.end() && lane->second.stage == Stage::Half)
                    stored = {to->disp, lane->second.got};
            } else if (const std::optional<int> written = WrittenXmm(h)) {
                xmm.erase(*written);
            }
        }
        if (WritesMemory(h) && !RipTarget(insn)) {
            const std::optional<MemRef> to = BaseDisp(h);
            const std::optional<std::int32_t> width = StoreWidth(h);
            if (to && to->base == kRsp && width) {
                for (auto slot = stack.begin(); slot != stack.end();)
                    slot = slot->first < to->disp + *width && to->disp < slot->first + 4 ? stack.erase(slot) : std::next(slot);
            } else {
                stack.clear();
            }
        }
        if (stored) stack[stored->first] = stored->second;
        if (const std::uint32_t written = Writes(h)) {
            if ((written >> kRax) & 1) eax.reset();
            if ((written >> kR8) & 1) pair.reset();
            if ((written >> kRsp) & 1) {
                stack.clear();
                pair.reset();
            }
        }
        if (h.rex_w && OneByte(h, 0x8B) && RipTarget(insn)) {
            global[RegField(h)] = *RipTarget(insn);
            vtable.erase(RegField(h));
            continue;
        }
        if (const auto mov = MovRegReg(h)) {
            if (global.count(mov->second)) global[mov->first] = global[mov->second];
            else global.erase(mov->first);
            if (vtable.count(mov->second)) vtable[mov->first] = vtable[mov->second];
            else vtable.erase(mov->first);
            continue;
        }
        if (h.rex_w && OneByte(h, 0x8B)) {
            const std::optional<MemRef> src = BaseDisp(h);
            const int to = RegField(h);
            if (src && src->disp == 0 && global.count(src->base)) {
                vtable[to] = global[src->base];
                global.erase(to);
                continue;
            }
        }
        if (h.rex_w && OneByte(h, 0x8D) && RegField(h) == kR8)
            if (const std::optional<MemRef> src = BaseDisp(h); src && src->base == kRsp) pair = src->disp;
        EraseWritten(global, h);
        EraseWritten(vtable, h);
    }
    if (!pair || !stack.count(*pair) || !stack.count(*pair + 4)) return std::nullopt;
    const Got& w = stack.at(*pair);
    const Got& hgt = stack.at(*pair + 4);
    if (w.renderer != hgt.renderer || w.slot == hgt.slot) return std::nullopt;
    return HudSpace{w.renderer, w.slot, hgt.slot};
}

}  // namespace

// The setter's mode (r9d) says how the element is placed; the profile names
// the modes its crosshair calls pass, and a call whose mode is not a constant
// cannot be sorted, so it refuses the feature.
std::optional<HudCursor> FindHudCursor(const Module& m, const profile::HudCursorRecipe& recipe, std::string& why) {
    const std::optional<std::vector<CursorSite>> found = CursorSites(m, recipe.elements, why);
    if (!found) return std::nullopt;
    const std::vector<CursorSite>& sites = *found;
    std::set<std::uintptr_t> setters;
    for (const CursorSite& s : sites) setters.insert(s.setter);
    if (setters.size() != 1) {
        why = std::to_string(setters.size()) + " functions are handed a HUD cursor element straight after its lookup";
        return std::nullopt;
    }
    std::vector<CursorSite> crosshairs;
    for (const CursorSite& s : sites) {
        if (!s.mode) {
            why = "the cursor setter call returning to RVA " + Hex(s.returnTo - m.base()) +
                  " passes a mode that is not a constant";
            return std::nullopt;
        }
        if (std::find(recipe.modes.begin(), recipe.modes.end(), *s.mode) != recipe.modes.end()) crosshairs.push_back(s);
    }
    if (crosshairs.empty()) {
        why = "none of the " + std::to_string(sites.size()) + " cursor setter calls passes a mode [hud_cursor] names";
        return std::nullopt;
    }
    std::set<HudSpace> spaces;
    for (const CursorSite& s : crosshairs)
        if (const std::optional<HudSpace> space = CentreSpace(m, s)) spaces.insert(*space);
    if (spaces.size() != 1 || !In(m.module.writable, spaces.begin()->renderer)) {
        why = std::to_string(spaces.size()) + " renderer globals and getter pairs give the HUD's centre";
        return std::nullopt;
    }
    HudCursor c;
    c.setter = static_cast<std::uint32_t>(*setters.begin() - m.base());
    for (const CursorSite& s : crosshairs) c.returns.push_back(static_cast<std::uint32_t>(s.returnTo - m.base()));
    std::sort(c.returns.begin(), c.returns.end());
    c.returns.erase(std::unique(c.returns.begin(), c.returns.end()), c.returns.end());
    for (const CursorSite& s : crosshairs)
        if (std::find(recipe.dots.begin(), recipe.dots.end(), s.element) != recipe.dots.end()) c.dots.push_back(static_cast<std::uint32_t>(s.returnTo - m.base()));
    c.renderer = static_cast<std::uint32_t>(spaces.begin()->renderer - m.base());
    c.widthSlot = spaces.begin()->width;
    c.heightSlot = spaces.begin()->height;
    return c;
}

}  // namespace uht::cry
