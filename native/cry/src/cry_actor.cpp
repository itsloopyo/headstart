// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_actor.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <tuple>
#include <vector>

#include "cry_calls.h"

namespace uht::cry {
namespace {

using calls::Call;
using calls::IsResult;
using calls::Val;

// Enough for a node's ProcessEvent: Crysis's zoom node runs to about 100.
constexpr int kNodeInsns = 250;

// The vtable calls each entry of the class's vtable makes, entry by entry; an
// entry whose code does not decode is left out. False, with `why` set, when
// the class has no RTTI vtable.
bool EntryCalls(const Module& m, const std::string& decorated, std::vector<std::vector<Call>>& out, std::string& why) {
    const std::uintptr_t vtable = RttiVtable(m.mem, m.module, decorated, why);
    if (!vtable) return false;
    for (const std::uintptr_t entry : VtableEntries(m.mem, m.module, vtable))
        if (auto c = calls::Calls(m, entry, kNodeInsns)) out.push_back(std::move(*c));
    return true;
}

// Whether the code after a call reads eax as a 32-bit integer (mov r32, eax,
// or cmp or test with eax) before it calls or branches anywhere, runs a
// two-byte opcode (the SSE forms that would take a float from xmm0) or
// overwrites rax: the call gives an int.
bool GivesInt(const Module& m, std::uintptr_t after) {
    std::uintptr_t at = after;
    for (int k = 0; k < 6; ++k) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn)) return false;
        const hde64s& h = insn.h;
        if (OneByte(h, 0xE8) || IndirectCall(h) || EndsStraightLine(h) || h.opcode == 0x0F) return false;
        const bool regs = (h.flags & F_MODRM) && h.modrm_mod == 3;
        if (!h.rex_w && !h.p_66) {
            if (regs && OneByte(h, 0x89) && RegField(h) == kRax) return true;
            if (regs && OneByte(h, 0x8B) && RmField(h) == kRax) return true;
            if ((OneByte(h, 0x39) || OneByte(h, 0x3B) || OneByte(h, 0x85)) &&
                (RegField(h) == kRax || (regs && RmField(h) == kRax)))
                return true;
        }
        if (Writes(h) & (1u << kRax)) return false;
        at += h.len;
    }
    return false;
}

// `mov rax, [rcx + disp]; ret`, or the same load cast to an interface base:
// `test rax, rax; je null; add rax, imm8; ret; null: xor eax, eax; ret`, the
// shape Crysis's CCryAction::GetIItemSystem has.
bool Getter(const Module& m, std::uintptr_t fn) {
    const std::uint8_t* p = At(m.code, fn, 20);
    if (!p || p[0] != 0x48 || p[1] != 0x8B || (p[2] != 0x41 && p[2] != 0x81)) return false;
    const std::uint8_t* q = p + (p[2] == 0x41 ? 4 : 7);
    if (q[0] == 0xC3) return true;
    static constexpr std::uint8_t cast[] = {0x48, 0x85, 0xC0, 0x74, 0x05, 0x48, 0x83, 0xC0};
    return std::equal(std::begin(cast), std::end(cast), q) && q[9] == 0xC3 && q[10] == 0x33 && q[11] == 0xC0 &&
           q[12] == 0xC3;
}

value::Step VCall(std::uint32_t slot) { return {value::Step::Kind::VCall, slot, std::nullopt}; }

}  // namespace

std::optional<value::Chain> FindHealth(const Module& m, const Framework& f, std::string& why) {
    std::set<std::uint32_t> slots;
    std::string refused;
    int classes = 0;
    const Val framework{Val::Kind::Global, static_cast<std::int64_t>(f.global)};
    for (const char* cls : {"CFlowActorCheckHealth", "CFlowActorGetHealth"}) {
        std::vector<std::vector<Call>> entries;
        std::string clsWhy;
        if (!EntryCalls(m, cls, entries, clsWhy)) {
            refused += std::string(cls) + ": " + clsWhy + "; ";
            continue;
        }
        ++classes;
        for (const std::vector<Call>& c : entries)
            for (std::size_t i = 0; i < c.size(); ++i) {
                // The actor system off the framework global, GetActor(id) on
                // it, then the first call on the actor.
                if (!c[i].OnItsObject() || !c[i].object.Same(framework)) continue;
                for (std::size_t j = i + 1; j < c.size(); ++j) {
                    if (!c[j].OnItsObject() || !IsResult(c[j].object, i) || c[j].arg.kind == Val::Kind::Unknown) continue;
                    for (std::size_t k = j + 1; k < c.size(); ++k)
                        if (c[k].OnItsObject() && IsResult(c[k].object, j)) {
                            if (GivesInt(m, c[k].at + c[k].len)) slots.insert(c[k].slot);
                            break;
                        }
                    break;
                }
            }
    }
    if (!classes) {
        why = "no actor health flow node (" + refused + ")";
        return std::nullopt;
    }
    if (slots.size() != 1) {
        why = std::to_string(slots.size()) +
              " slots are what the actor health flow nodes ask the actor for and read as an integer";
        return std::nullopt;
    }
    value::Step health = VCall(*slots.begin());
    health.int32 = true;
    return value::Chain{static_cast<std::uint32_t>(f.global - m.base()), {VCall(f.getClientActor), health}};
}

std::optional<value::Chain> FindZoomed(const Module& game, const Module& framework, const Framework& f, std::string& why) {
    std::vector<std::vector<Call>> entries;
    if (!EntryCalls(game, "CFlowNode_WeaponCheckZoom", entries, why)) return std::nullopt;
    // The actor's GetInventory, the inventory's GetCurrentItem, the slot the
    // item system comes through, its GetItem, the item's GetIWeapon and the
    // weapon's IsZoomed.
    using Slots = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>;
    std::set<Slots> found;
    const auto result = [](const Val& v) { return v.kind == Val::Kind::Result && v.off == 0; };
    for (const std::vector<Call>& c : entries) {
        // The call on `v`'s producer, when `v` is a call's unadjusted result.
        const auto from = [&](const Val& v) -> const Call* {
            return result(v) && c[static_cast<std::size_t>(v.of)].OnItsObject() ? &c[static_cast<std::size_t>(v.of)]
                                                                                 : nullptr;
        };
        // The game's GetIGameFramework, a call on a module global.
        const auto gameFramework = [&](const Val& v) -> const Call* {
            const Call* g = from(v);
            return g && g->object.kind == Val::Kind::Global && g->object.off == 0 ? g : nullptr;
        };
        for (std::size_t d = 0; d < c.size(); ++d) {
            // item = framework->GetIItemSystem()->GetItem(actor->GetInventory()->GetCurrentItem())
            const Call& item = c[d];
            if (!item.OnItsObject() || !result(item.object) || !result(item.arg)) continue;
            const Call* system = from(item.object);
            const Call* current = from(item.arg);
            if (!system || !current) continue;
            const Call* framework1 = gameFramework(system->object);
            const Call* inventory = from(current->object);
            if (!framework1 || !inventory) continue;
            // actor = framework->GetIActorSystem()->GetActor(id), off the same global and slot
            const Call* actor = from(inventory->object);
            if (!actor || actor->arg.kind == Val::Kind::Unknown) continue;
            const Call* actors = from(actor->object);
            const Call* framework2 = actors ? gameFramework(actors->object) : nullptr;
            if (!framework2 || !framework2->object.Same(framework1->object) || framework2->slot != framework1->slot)
                continue;
            // weapon = item->GetIWeapon(); weapon->IsZoomed()
            for (std::size_t e = d + 1; e < c.size(); ++e) {
                if (!c[e].OnItsObject() || !IsResult(c[e].object, d)) continue;
                for (std::size_t z = e + 1; z < c.size(); ++z)
                    if (c[z].OnItsObject() && IsResult(c[z].object, e)) {
                        found.insert({inventory->slot, current->slot, system->slot, item.slot, c[e].slot, c[z].slot});
                        break;
                    }
                break;
            }
        }
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " ways the weapon zoom node asks the current weapon whether it is zoomed";
        return std::nullopt;
    }
    const auto [inventory, current, system, item, weapon, zoomed] = *found.begin();
    const std::vector<std::uintptr_t> slots = VtableEntries(framework.mem, framework.module, f.vtable);
    if (system % 8 || system / 8 >= slots.size() || !Getter(framework, slots[system / 8])) {
        why = "the framework's slot " + Hex(system) + ", which the zoom node takes the item system through, is not a getter";
        return std::nullopt;
    }
    // #0 the framework, #1 the actor, #2 its inventory, #3 the current item's
    // id, #4 the item system, #5 the item, #6 its weapon.
    value::Step itemSystem = VCall(system), itemOf = VCall(item);
    itemSystem.on = std::uint8_t{0};
    itemOf.argOf = std::uint8_t{3};
    return value::Chain{static_cast<std::uint32_t>(f.global - framework.base()),
                        {VCall(f.getClientActor), VCall(inventory), VCall(current), itemSystem, itemOf, VCall(weapon),
                         VCall(zoomed)}};
}

std::optional<value::Chain> FindWeaponZoom(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& game, const cameraunlock::memory::CodeMap& gameMap,
                                           const cameraunlock::memory::ModuleMap& framework, const cameraunlock::memory::CodeMap& frameworkMap, const Framework& f,
                                           std::string& why) {
    const std::vector<Code> gameCode = ReadCode(mem, game), frameworkCode = ReadCode(mem, framework);
    return FindZoomed({mem, game, gameMap, gameCode}, {mem, framework, frameworkMap, frameworkCode}, f, why);
}

}  // namespace uht::cry
