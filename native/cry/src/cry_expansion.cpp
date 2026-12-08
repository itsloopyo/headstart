// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_expansion.h"

#include <set>
#include <utility>
#include <vector>

namespace uht::cry {
namespace {

bool ReturnsFalse(const Module& m, std::uintptr_t fn) {
    const std::uint8_t* p = At(m.code, fn, 3);
    return p && (p[0] == 0x30 || p[0] == 0x31 || p[0] == 0x32 || p[0] == 0x33) && p[1] == 0xC0 && p[2] == 0xC3;
}

// Whether an instruction's operands name rdx, r8 or r9, the argument
// registers after this. It errs towards yes: every two-byte form but cmovcc,
// jcc, setcc, movzx, movsx and the long nop counts as naming one, and so does
// every x87 form, though some of them name only other registers, as a state
// query has no use for any of them.
bool NamesArgument(const hde64s& h) {
    const auto argument = [](int r) { return r == kRdx || r == kR8 || r == 9; };
    const std::uint8_t o = h.opcode, o2 = h.opcode2;
    if (o == 0x0F && !((o2 >= 0x40 && o2 <= 0x4F) || (o2 >= 0x80 && o2 <= 0x9F) || o2 == 0xB6 || o2 == 0xB7 ||
                       o2 == 0xBE || o2 == 0xBF || o2 == 0x1F))
        return true;
    if (o >= 0xD8 && o <= 0xDF) return true;
    if ((o >= 0x50 && o <= 0x5F) || (o >= 0x90 && o <= 0x97) || (o >= 0xB0 && o <= 0xBF))
        return argument((o & 7) | (h.rex_b << 3));
    if (!(h.flags & F_MODRM)) return false;
    // In these the reg field is part of the opcode.
    const bool extension = o == 0x0F ? o2 == 0x1F || (o2 >= 0x90 && o2 <= 0x9F)
                                     : (o >= 0x80 && o <= 0x83) || o == 0x8F || o == 0xC0 || o == 0xC1 || o == 0xC6 ||
                                           o == 0xC7 || (o >= 0xD0 && o <= 0xD3) || o == 0xF6 || o == 0xF7 ||
                                           o == 0xFE || o == 0xFF;
    if (!extension && argument(RegField(h))) return true;
    if (h.modrm_mod == 3) return argument(RmField(h));
    if (h.flags & F_SIB) return argument(h.sib_base | (h.rex_b << 3)) || argument(h.sib_index | (h.rex_x << 3));
    return !(h.modrm_mod == 0 && h.modrm_rm == 5) && argument(RmField(h));
}

// The query a Warhorse actor expansion answers from its current state:
// `if (machine = this->field) and not machine->busy(): return
// machine->current->query()`, two vcalls and no other call. It takes nothing
// but its this, since a value chain's call hands it nothing else: a function
// that names an argument register is not one. One that hands an argument on
// to its vcalls without touching it names none, and is not told apart.
std::optional<std::uint32_t> StateQuerySlot(const Module& m, std::uintptr_t root) {
    const cameraunlock::memory::Range part = m.map.PartAt(root);
    if (part.begin != root || part.end - part.begin > 0x80) return std::nullopt;
    std::vector<Insn> body;
    for (std::uintptr_t at = root; at < part.end;) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn) || NamesArgument(insn.h)) return std::nullopt;
        body.push_back(insn);
        at += insn.h.len;
    }
    std::vector<std::size_t> calls;
    int machine = -1;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const hde64s& h = body[k].h;
        if (OneByte(h, 0xE8)) return std::nullopt;
        if (IndirectCall(h)) calls.push_back(k);
        if (machine < 0 && h.rex_w && OneByte(h, 0x8B))
            if (const std::optional<MemRef> src = BaseDisp(h); src && src->base == kRcx) machine = RegField(h);
    }
    if (calls.size() != 2 || machine < 0 || calls[1] < 2) return std::nullopt;
    bool guarded = false;
    for (std::size_t k = 0; k < calls[0]; ++k)
        if (const auto mov = MovRegReg(body[k].h); mov && mov->first == kRcx && mov->second == machine) guarded = true;
    const hde64s& current = body[calls[1] - 2].h;
    const std::optional<MemRef> query = BaseDisp(body[calls[1]].h);
    if (!guarded || !current.rex_w || !OneByte(current, 0x8B) || RegField(current) != kRcx || !BaseDisp(current) ||
        BaseDisp(current)->base != machine || !LoadsFrom(body[calls[1] - 1].h, kRax, kRcx, 0) || !query ||
        query->base != kRax || query->disp < 0)
        return std::nullopt;
    return static_cast<std::uint32_t>(query->disp);
}

// What every [values] recipe on one Warhorse actor expansion shares: the type
// id its class returns, the container slot and field it is fetched through,
// and every function called by code that also fetches it.
struct Expansion {
    std::uint8_t type = 0;
    std::uint32_t slot = 0;
    std::int32_t field = 0;
    std::set<std::uintptr_t> calledAlongside;
};

std::optional<Expansion> FindExpansion(const Module& m, const std::string& name, std::string& why) {
    const std::uintptr_t vtable = RttiVtable(m.mem, m.module, name, why);
    if (!vtable) return std::nullopt;
    std::set<std::uint8_t> types;
    for (const std::uintptr_t fn : VtableEntries(m.mem, m.module, vtable)) {
        const std::uint8_t* p = At(m.code, fn, 3);
        if (p[0] == 0xB0 && p[2] == 0xC3) types.insert(p[1]);
    }
    if (types.size() != 1) {
        why = std::to_string(types.size()) + " type ids are returned by entries of " + name + "'s vtable";
        return std::nullopt;
    }
    Expansion e;
    e.type = *types.begin();

    // The getter: `mov dl, type; call [rax+slot]`, then the result's own type
    // compared with the same id.
    std::set<std::uint32_t> slots;
    std::set<std::uintptr_t> getters;
    for (const Code& c : m.code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 2 <= n; ++i) {
            if (c.bytes[i] != 0xB2 || c.bytes[i + 1] != e.type) continue;
            const std::uintptr_t at = c.range.begin + i;
            const std::vector<Insn> insns = Straight(m, at, 16);
            for (std::size_t k = 1; k < insns.size() && k < 4; ++k) {
                const std::optional<MemRef> slot = BaseDisp(insns[k].h);
                if (!IndirectCall(insns[k].h) || !slot || slot->base != kRax) continue;
                bool compared = false;
                for (std::size_t j = k + 1; j < insns.size(); ++j)
                    compared = compared || (OneByte(insns[j].h, 0x3C) && insns[j].h.imm.imm8 == e.type);
                if (compared && m.map.RootOf(at)) {
                    slots.insert(static_cast<std::uint32_t>(slot->disp));
                    getters.insert(m.map.RootOf(at));
                }
                break;
            }
        }
    }
    if (slots.size() != 1) {
        why = std::to_string(slots.size()) + " container slots are asked for expansion type " + std::to_string(e.type);
        return std::nullopt;
    }
    e.slot = *slots.begin();

    std::map<std::int32_t, int> fields;
    std::set<std::uintptr_t> callers;
    for (const Code& c : m.code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 7; i + 5 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if ((p[0] != 0xE8 && p[0] != 0xE9) || !getters.count(c.range.begin + i + 5 + I32(p + 1))) continue;
            if (const std::uintptr_t root = m.map.RootOf(c.range.begin + i)) callers.insert(root);
            for (const std::size_t back : {std::size_t{7}, std::size_t{4}}) {
                Insn load;
                if (!Decode(c.bytes.data() + i - back, c.range.begin + i - back, load) || load.h.len != back) continue;
                const std::optional<MemRef> src = BaseDisp(load.h);
                if (load.h.rex_w && OneByte(load.h, 0x8B) && RegField(load.h) == kRcx && src && src->base != kRsp) {
                    ++fields[src->disp];
                    break;
                }
            }
        }
    }
    const Tally<std::int32_t> tally = Count(fields);
    e.field = tally.best;
    if (tally.most < 8 || tally.most < 2 * tally.next || e.field < 0) {
        why = "no field is clearly where the expansion getter's callers load the container from (" +
              std::to_string(tally.most) + " loads of the most used, " + std::to_string(tally.next) + " of the next)";
        return std::nullopt;
    }
    for (const std::uintptr_t caller : callers) {
        const std::optional<std::vector<Insn>> listed = Listing(m.code, m.map, caller);
        if (!listed) {
            why = "the expansion getter's caller at RVA " + Hex(caller - m.base()) + " does not decode";
            return std::nullopt;
        }
        for (const Insn& insn : *listed)
            if (OneByte(insn.h, 0xE8) || OneByte(insn.h, 0xE9)) e.calledAlongside.insert(RelTarget(insn));
    }
    return e;
}

// Every function shaped as a state query, with the slot it asks the current
// state for.
std::vector<std::pair<std::uintptr_t, std::uint32_t>> StateQueries(const Module& m) {
    std::set<std::uintptr_t> roots;
    for (const Code& c : m.code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 5 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] == 0x48 && p[1] == 0x8B && p[2] == 0x01 && p[3] == 0xFF && p[4] == 0x90)
                if (const std::uintptr_t root = m.map.RootOf(c.range.begin + i)) roots.insert(root);
        }
    }
    std::vector<std::pair<std::uintptr_t, std::uint32_t>> out;
    for (const std::uintptr_t root : roots)
        if (const std::optional<std::uint32_t> query = StateQuerySlot(m, root)) out.push_back({root, *query});
    return out;
}

// [values] recipe "expansion_state": the player's actor (GetClientActor), the
// container of its expansions at the field most calls of the expansion
// getter load it from, the expansion by the type id its class returns, and the
// one state query, called by code that also fetches the expansion, that the
// state class answers with code of its own.
std::optional<value::Chain> FindExpansionState(const Module& m, const Framework& f, const Expansion& e,
                                              const std::vector<std::pair<std::uintptr_t, std::uint32_t>>& queries,
                                              const profile::Recipe& recipe, std::string& why) {
    const std::uintptr_t state = RttiVtable(m.mem, m.module, recipe.state, why);
    if (!state) return std::nullopt;
    const std::vector<std::uintptr_t> stateEntries = VtableEntries(m.mem, m.module, state);
    std::vector<std::uintptr_t> answered;
    for (const auto& [root, query] : queries) {
        if (!e.calledAlongside.count(root) || query % 8 || query / 8 >= stateEntries.size()) continue;
        if (!ReturnsFalse(m, stateEntries[query / 8])) answered.push_back(root);
    }
    if (answered.size() != 1) {
        why = std::to_string(answered.size()) + " state queries called alongside the " + recipe.expansion +
              " getter are answered by " + recipe.state + " with code of its own";
        return std::nullopt;
    }
    return value::Chain{static_cast<std::uint32_t>(f.global - m.base()),
                        {{value::Step::Kind::VCall, f.getClientActor, std::nullopt},
                         {value::Step::Kind::Read, static_cast<std::uint32_t>(e.field), std::nullopt},
                         {value::Step::Kind::VCall, e.slot, e.type},
                         {value::Step::Kind::Call, static_cast<std::uint32_t>(answered.front() - m.base()), std::nullopt}}};
}

}  // namespace

void FindExpansionStates(const Module& m, const std::optional<Framework>& framework,
                         const std::map<std::string, profile::Recipe>& recipes,
                         std::map<std::string, value::Chain>& values, std::map<std::string, std::string>& missing) {
    std::map<std::string, std::pair<std::optional<Expansion>, std::string>> expansions;
    std::optional<std::vector<std::pair<std::uintptr_t, std::uint32_t>>> queries;
    for (const auto& [name, recipe] : recipes) {
        std::string why;
        std::optional<value::Chain> chain;
        if (!framework) {
            why = "the framework was not found";
        } else {
            auto found = expansions.find(recipe.expansion);
            if (found == expansions.end()) {
                std::string refused;
                std::optional<Expansion> e = FindExpansion(m, recipe.expansion, refused);
                found = expansions.emplace(recipe.expansion, std::pair{std::move(e), std::move(refused)}).first;
            }
            if (!found->second.first) {
                why = found->second.second;
            } else {
                if (!queries) queries = StateQueries(m);
                chain = FindExpansionState(m, *framework, *found->second.first, *queries, recipe, why);
            }
        }
        if (chain) values[name] = std::move(*chain);
        else missing[name] = why;
    }
}

}  // namespace uht::cry
