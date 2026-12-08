// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_framework.h"

#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "cry_discovery.h"

namespace uht::cry {
namespace {

// A vcall on an object loaded from a module global, inlined:
// `mov rcx, [rip+global]; mov rax, [rcx]; call [rax+slot]`, after at most a
// `sub rsp` of the prologue.
std::optional<std::pair<std::uintptr_t, std::uint32_t>> GlobalVcall(const std::vector<Insn>& insns, std::size_t k) {
    if (k + 3 > insns.size()) return std::nullopt;
    const Insn& load = insns[k];
    const std::optional<std::uintptr_t> global = RipTarget(load);
    if (!global || !load.h.rex_w || !OneByte(load.h, 0x8B) || RegField(load.h) != kRcx) return std::nullopt;
    if (!LoadsFrom(insns[k + 1].h, kRax, kRcx, 0)) return std::nullopt;
    const hde64s& call = insns[k + 2].h;
    const std::optional<MemRef> slot = BaseDisp(call);
    if (!IndirectCall(call) || !slot || slot->base != kRax || slot->disp < 0) return std::nullopt;
    return std::pair{*global, static_cast<std::uint32_t>(slot->disp)};
}

// Whether the bool the call at body[call] returns is negated: `test al, al`
// or `cmp al, <reg>` within the next three instructions, then a `jne` past a
// `mov <reg8>, 1`.
bool Negated(const std::vector<Insn>& body, std::size_t call) {
    for (std::size_t k = call + 1; k < body.size() && k <= call + 3; ++k) {
        const hde64s& h = body[k].h;
        const bool tested = (OneByte(h, 0x84) && h.modrm == 0xC0 && !HasRex(h)) ||
                            (OneByte(h, 0x38) && h.modrm_mod == 3 && RmField(h) == kRax) ||
                            (OneByte(h, 0x3A) && h.modrm_mod == 3 && RegField(h) == kRax);
        if (!tested) continue;
        if (k + 2 >= body.size()) return false;
        const hde64s& branch = body[k + 1].h;
        const hde64s& set = body[k + 2].h;
        return (OneByte(branch, 0x75) || TwoByte(branch, 0x85)) && set.opcode >= 0xB0 && set.opcode <= 0xB7 &&
               set.imm.imm8 == 1;
    }
    return false;
}

// The byte field of `this` a framework entry tests first: `cmp byte
// [rcx+field], <reg or 0>` within its first `count` instructions.
std::optional<std::int32_t> FirstByteTest(const Module& m, std::uintptr_t entry, int count) {
    for (const Insn& insn : Straight(m, entry, count)) {
        const std::optional<MemRef> at = BaseDisp(insn.h);
        if (at && at->base == kRcx && (OneByte(insn.h, 0x38) || (OneByte(insn.h, 0x80) && insn.h.modrm_reg == 7)))
            return at->disp;
    }
    return std::nullopt;
}

// IsGamePaused where no condition is registered as "in game" (Crysis
// CryAction.dll): the "PauseGame" script bind, registered with its function
// taken just before its name, calls the framework's PauseGame(pause, force)
// through the framework global; IGameFramework declares IsGamePaused straight
// after it, and the entry there tests first the flag PauseGame compares with
// what it is asked for (Crysis: the bind at RVA 0x32D830 calls +0x68, whose
// first compare is byte +0x8; +0x70 is `cmp byte [rcx+0x8], 0`, then the timer).
std::optional<value::Chain> PausedByBind(const Module& m, const Framework& f, std::string& why) {
    std::set<std::uint32_t> slots;
    const auto names = Strings(m.mem, m.module, {"PauseGame"});
    for (const std::uintptr_t s : names.at("PauseGame"))
        for (const std::uintptr_t ref : LeasOf(m.code, s)) {
            const std::optional<std::vector<Insn>> registers = FunctionOf(m, ref);
            if (!registers) {
                why = "the function naming \"PauseGame\" at RVA " + Hex(ref - m.base()) + " does not decode";
                return std::nullopt;
            }
            for (const Insn& insn : *registers) {
                if (insn.at < ref - 0x20 || insn.at >= ref) continue;
                const std::optional<std::uintptr_t> fn = RipTarget(insn);
                if (!OneByte(insn.h, 0x8D) || RegField(insn.h) != kRax || !fn || !m.module.InCode(*fn)) continue;
                // In the bind, read in address order across its branches (the
                // Crysis bind jumps over its argument checks to the call): rcx
                // loaded from the framework global, then `mov rax, [rcx]; call
                // [rax+slot]` with rcx untouched.
                const std::optional<std::vector<Insn>> bind = FunctionOf(m, *fn);
                if (!bind) {
                    why = "the \"PauseGame\" script bind at RVA " + Hex(*fn - m.base()) + " does not decode";
                    return std::nullopt;
                }
                bool framework = false, vtable = false;
                for (const Insn& i : *bind) {
                    const hde64s& h = i.h;
                    if (h.rex_w && OneByte(h, 0x8B) && RegField(h) == kRcx && RipTarget(i)) {
                        framework = *RipTarget(i) == f.global;
                        vtable = false;
                        continue;
                    }
                    if (framework && LoadsFrom(h, kRax, kRcx, 0)) {
                        vtable = true;
                        continue;
                    }
                    if (IndirectCall(h)) {
                        const std::optional<MemRef> slot = BaseDisp(h);
                        if (framework && vtable && slot && slot->base == kRax && slot->disp >= 0)
                            slots.insert(static_cast<std::uint32_t>(slot->disp));
                        framework = vtable = false;
                        continue;
                    }
                    const std::uint32_t written = Writes(h);
                    if (written & (1u << kRcx)) framework = vtable = false;
                    if (written & (1u << kRax)) vtable = false;
                }
            }
        }
    if (slots.size() != 1) {
        why = "no condition is registered as \"in game\", and " + std::to_string(slots.size()) +
              " framework slots are called by the \"PauseGame\" script bind";
        return std::nullopt;
    }
    const std::uint32_t pause = *slots.begin();
    const std::vector<std::uintptr_t> entries = VtableEntries(m.mem, m.module, f.vtable);
    if (pause / 8 + 1 >= entries.size()) {
        why = "the framework vtable ends at PauseGame's +" + Hex(pause);
        return std::nullopt;
    }
    // PauseGame saves registers first (Crysis: 9 instructions in); IsGamePaused
    // tests at once, after at most a `sub rsp`.
    const std::optional<std::int32_t> asked = FirstByteTest(m, entries[pause / 8], 12);
    const std::optional<std::int32_t> tested = FirstByteTest(m, entries[pause / 8 + 1], 2);
    if (!asked || tested != asked) {
        why = "the framework entry after PauseGame's +" + Hex(pause) + " does not first test the flag PauseGame compares";
        return std::nullopt;
    }
    return value::Chain{static_cast<std::uint32_t>(f.global - m.base()),
                        {{value::Step::Kind::VCall, pause + 8, std::nullopt}}};
}

const std::vector<std::string> kTasks = {"InitView.ClientActor", "InitActionMap.ClientActor"};

}  // namespace

bool NamesContextTasks(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    for (const auto& [name, at] : Strings(mem, module, kTasks))
        if (!at.empty()) return true;
    return false;
}

// CryAction's context establishment tasks name themselves with a leaf
// `lea rax, "<name>"; ret`, and a later entry of the same vtable, Execute,
// begins `CCryAction::GetCryAction()->GetClientActor()` inlined (KCD2 global
// 0x5497F70 slot 0x200, KCD1 0x3785D88 0x220, Prey 0x24AB2C8 0x228).
// The constructor that stores itself in that global stores its vtable before
// that, the most derived class's last.
std::optional<Framework> FindFramework(const Module& m, std::string& why) {
    std::set<std::uintptr_t> leaves;
    for (const auto& [name, at] : Strings(m.mem, m.module, kTasks))
        for (const std::uintptr_t s : at)
            for (const std::uintptr_t lea : LeasOf(m.code, s)) {
                const std::uint8_t* p = At(m.code, lea, 8);
                if (p[0] == 0x48 && p[1] == 0x8D && p[2] == 0x05 && p[7] == 0xC3) leaves.insert(lea);
            }
    if (leaves.empty()) {
        why = "no context establishment task names itself InitView.ClientActor or InitActionMap.ClientActor";
        return std::nullopt;
    }
    std::set<std::pair<std::uintptr_t, std::uint32_t>> calls;
    for (const auto& [leaf, slots] : QwordsOf(m.mem, m.module, leaves))
        for (const std::uintptr_t slot : slots)
            for (std::uintptr_t k = 1; k <= 4; ++k) {
                const std::uintptr_t fn = m.mem.Ptr(slot + k * 8);
                if (!m.module.InCode(fn)) break;
                const std::vector<Insn> insns = Straight(m, fn, 4);
                const std::size_t first = !insns.empty() && insns[0].h.rex_w && OneByte(insns[0].h, 0x83) &&
                                                  insns[0].h.modrm_reg == 5 && RmField(insns[0].h) == kRsp
                                              ? 1
                                              : 0;
                if (const auto call = GlobalVcall(insns, first); call && In(m.module.writable, call->first))
                    calls.insert(*call);
            }
    if (calls.size() != 1) {
        why = std::to_string(calls.size()) + " framework globals and GetClientActor slots in the tasks' Execute";
        for (const auto& [global, slot] : calls) why += " " + Hex(global - m.base()) + "+" + Hex(slot);
        return std::nullopt;
    }
    Framework f;
    f.global = calls.begin()->first;
    f.getClientActor = calls.begin()->second;

    std::set<std::uintptr_t> vtables;
    for (const Code& c : m.code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if ((p[0] != 0x48 && p[0] != 0x4C) || p[1] != 0x89 || (p[2] & 0xC7) != 0x05) continue;
            const std::uintptr_t store = c.range.begin + i;
            if (store + 7 + I32(p + 3) != f.global) continue;
            std::set<int> self{kRcx};
            std::map<int, std::uintptr_t> leas;
            bool storesSelf = false;
            std::uintptr_t vtable = 0;
            const std::optional<std::vector<Insn>> fn = FunctionOf(m, store);
            if (!fn) {
                why = "the function storing to the framework global at RVA " + Hex(store - m.base()) + " does not decode";
                return std::nullopt;
            }
            for (const Insn& insn : *fn) {
                const hde64s& h = insn.h;
                if (insn.at == store) storesSelf = self.count(RegField(h)) > 0;
                if (const auto mov = MovRegReg(h)) {
                    if (self.count(mov->second)) self.insert(mov->first);
                    else self.erase(mov->first);
                    if (leas.count(mov->second)) leas[mov->first] = leas[mov->second];
                    else leas.erase(mov->first);
                    continue;
                }
                if (OneByte(h, 0x8D) && RipTarget(insn)) {
                    self.erase(RegField(h));
                    leas[RegField(h)] = *RipTarget(insn);
                    continue;
                }
                if (h.rex_w && OneByte(h, 0x89) && leas.count(RegField(h))) {
                    const std::optional<MemRef> to = BaseDisp(h);
                    if (insn.at < store && to && to->disp == 0 && self.count(to->base)) vtable = leas[RegField(h)];
                }
                if (OneByte(h, 0xE8) || IndirectCall(h)) {
                    KillVolatile(self);
                    KillVolatile(leas);
                    continue;
                }
                EraseWritten(self, h);
                EraseWritten(leas, h);
            }
            if (storesSelf && vtable && In(m.module.readonly, vtable)) vtables.insert(vtable);
        }
    }
    if (vtables.size() != 1) {
        why = std::to_string(vtables.size()) + " vtables stored by a function that stores itself in the framework global " +
              Hex(f.global - m.base());
        return std::nullopt;
    }
    f.vtable = *vtables.begin();
    const std::vector<std::uintptr_t> entries = VtableEntries(m.mem, m.module, f.vtable);
    if (f.getClientActor / 8 >= entries.size()) {
        why = "the framework vtable has no entry at GetClientActor's +" + Hex(f.getClientActor);
        return std::nullopt;
    }

    // GetClientEntity: `GetEntitySystem()->GetEntity(GetClientActorId())`,
    // `mov rax, [rcx]; call [rax+id]; mov rcx, [rip+gEnv entity system]; ...;
    // mov edx, eax; ...; jmp <GetEntity>`.
    std::vector<std::uint32_t> entity;
    for (std::size_t k = 0; k < entries.size(); ++k) {
        const std::vector<Insn> insns = Straight(m, entries[k], 12);
        for (std::size_t j = 0; j + 3 <= insns.size(); ++j) {
            if (!LoadsFrom(insns[j].h, kRax, kRcx, 0) || !IndirectCall(insns[j + 1].h)) continue;
            const Insn& system = insns[j + 2];
            if (!RipTarget(system) || !system.h.rex_w || !OneByte(system.h, 0x8B) || RegField(system.h) != kRcx) break;
            bool id = false, tail = false;
            for (std::size_t r = j + 3; r < insns.size(); ++r) {
                const hde64s& h = insns[r].h;
                if (!h.rex_w && h.modrm_mod == 3 &&
                    ((OneByte(h, 0x8B) && RegField(h) == kRdx && RmField(h) == kRax) ||
                     (OneByte(h, 0x89) && RmField(h) == kRdx && RegField(h) == kRax)))
                    id = true;
                if (OneByte(h, 0xFF) && h.modrm_reg == 4) {
                    tail = true;
                    break;
                }
                if (OneByte(h, 0xE8) || IndirectCall(h) || EndsStraightLine(h)) break;
            }
            if (id && tail) entity.push_back(static_cast<std::uint32_t>(k * 8));
            break;
        }
    }
    if (entity.size() == 1) f.getClientEntity = entity.front();
    else f.clientEntityWhy = std::to_string(entity.size()) + " framework vtable entries are shaped as GetClientEntity";
    return f;
}

// The pause the game itself reports: the "in game" condition registered by
// name, `IsGameStarted() && !IsGamePaused()`, whose function is taken just
// before the name and makes two framework calls, IsGamePaused the one whose
// result it negates.
std::optional<value::Chain> FindPaused(const Module& m, const Framework& f, std::string& why) {
    const auto names = Strings(m.mem, m.module, {"in game"});
    if (names.at("in game").empty()) return PausedByBind(m, f, why);
    std::set<std::uint32_t> slots;
    int conditions = 0;
    for (const std::uintptr_t s : names.at("in game"))
        for (const std::uintptr_t ref : LeasOf(m.code, s)) {
            const std::optional<std::vector<Insn>> registers = FunctionOf(m, ref);
            if (!registers) {
                why = "the function naming \"in game\" at RVA " + Hex(ref - m.base()) + " does not decode";
                return std::nullopt;
            }
            for (const Insn& insn : *registers) {
                if (insn.at < ref - 0x20 || insn.at >= ref) continue;
                const std::optional<std::uintptr_t> fn = RipTarget(insn);
                if (!OneByte(insn.h, 0x8D) || RegField(insn.h) != kRax || !fn || !m.module.InCode(*fn)) continue;
                if (!m.map.RootOf(*fn)) continue;
                std::vector<std::uint32_t> called, negated;
                const std::optional<std::vector<Insn>> listed = Listing(m.code, m.map, *fn);
                if (!listed) {
                    why = "the condition at RVA " + Hex(*fn - m.base()) + " does not decode";
                    return std::nullopt;
                }
                const std::vector<Insn>& body = *listed;
                for (std::size_t k = 0; k < body.size(); ++k)
                    if (const auto call = GlobalVcall(body, k); call && call->first == f.global) {
                        called.push_back(call->second);
                        if (Negated(body, k + 2)) negated.push_back(call->second);
                    }
                ++conditions;
                if (called.size() == 2 && called[0] != called[1] && negated.size() == 1) slots.insert(negated[0]);
                else slots.insert(0xFFFFFFFF);
            }
        }
    if (slots.size() != 1 || *slots.begin() == 0xFFFFFFFF) {
        why = names.at("in game").empty() ? "no \"in game\" string"
              : conditions               ? "the \"in game\" conditions do not make two framework calls and negate one of them"
                                         : "no condition registered as \"in game\" takes a function just before its name";
        return std::nullopt;
    }
    return value::Chain{static_cast<std::uint32_t>(f.global - m.base()),
                        {{value::Step::Kind::VCall, *slots.begin(), std::nullopt}}};
}

// Whether a cutscene is playing, as CryAction's view system counts them:
// IGameFramework::GetIViewSystem()->IsPlayingCutScene(), which is
// `cmp dword [rcx+count], 0; seta al; ret` in CViewSystem's vtable, the count
// the movie system's begin and end of a cut-scene sequence step. CCryAction
// keeps the view system it makes where its constructor's caller stores it,
// and the framework's getter of that field is GetIViewSystem. KCD1: slot
// 0x98 over +0x70, the view system at framework +0x530 through slot 0xE8;
// KCD2 the same slots, the view system at +0x538. Needs RTTI (Prey has none
// for engine classes).
std::optional<value::Chain> FindCutscene(const Module& m, const Framework& f, std::string& why) {
    const std::uintptr_t vtable = RttiVtable(m.mem, m.module, "CViewSystem", why);
    if (!vtable) return std::nullopt;
    const std::vector<std::uintptr_t> entries = VtableEntries(m.mem, m.module, vtable);
    std::vector<std::uint32_t> playing;
    for (std::size_t k = 0; k < entries.size(); ++k) {
        const std::uint8_t* p = At(m.code, entries[k], 9);
        // Crysis: `xor eax, eax; cmp [rcx+count], eax; seta al; ret`.
        if (p && ((p[0] == 0x83 && p[1] == 0x79 && p[3] == 0x00 && p[4] == 0x0F && p[5] == 0x97 && p[6] == 0xC0 && p[7] == 0xC3) ||
                  (p[0] == 0x33 && p[1] == 0xC0 && p[2] == 0x39 && p[3] == 0x41 && p[5] == 0x0F && p[6] == 0x97 && p[7] == 0xC0 &&
                   p[8] == 0xC3)))
            playing.push_back(static_cast<std::uint32_t>(k * 8));
    }
    if (playing.size() != 1) {
        why = std::to_string(playing.size()) + " CViewSystem vtable entries are shaped as IsPlayingCutScene";
        return std::nullopt;
    }

    // The constructor takes the vtable's address; whoever calls it stores the
    // new view system from rax into its own field within 0x20 bytes.
    const std::set<std::uintptr_t> ctors = FunctionsTaking(m.code, m.map, vtable);
    std::set<std::int32_t> fields;
    for (const Code& c : m.code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 5 + 0x20 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0xE8 || !ctors.count(c.range.begin + i + 5 + I32(p + 1))) continue;
            for (std::size_t j = i + 5; j < i + 5 + 0x20 - 7; ++j) {
                const std::uint8_t* q = c.bytes.data() + j;
                // mov [reg+disp32], rax, any base but rsp and rbp.
                if (q[0] == 0x48 && q[1] == 0x89 && (q[2] & 0xF8) == 0x80 && (q[2] & 7) != 4 && (q[2] & 7) != 5) {
                    fields.insert(I32(q + 3));
                    break;
                }
            }
        }
    }
    if (fields.size() != 1) {
        why = std::to_string(fields.size()) + " fields are handed the view system CViewSystem's constructor makes";
        return std::nullopt;
    }
    const std::int32_t field = *fields.begin();
    std::vector<std::uint32_t> getters;
    const std::vector<std::uintptr_t> framework = VtableEntries(m.mem, m.module, f.vtable);
    for (std::size_t k = 0; k < framework.size(); ++k) {
        const std::uint8_t* p = At(m.code, framework[k], 8);
        if (p && p[0] == 0x48 && p[1] == 0x8B && p[2] == 0x81 && I32(p + 3) == field && p[7] == 0xC3)
            getters.push_back(static_cast<std::uint32_t>(k * 8));
    }
    if (getters.size() != 1) {
        why = std::to_string(getters.size()) + " framework vtable entries return the view system at +" + Hex(field);
        return std::nullopt;
    }
    return value::Chain{static_cast<std::uint32_t>(f.global - m.base()),
                        {{value::Step::Kind::VCall, getters.front(), std::nullopt},
                         {value::Step::Kind::VCall, playing.front(), std::nullopt}}};
}

// Whether the player is dead, as the game's own "player is dead" flow node
// asks it: its ProcessEvent takes GetClientActor() from the framework and asks
// the actor (handed it in rcx), either through its vtable (KCD2: +0x130) or by a direct call to
// the one IsDead the build has (KCD1: RVA 0x36DB90, true at a health of 0 or less). The
// node's class is CFlowPlayerIsDead in whatever namespace the game put it
// (Warhorse's wh::entitymodule), found by its RTTI.
std::optional<value::Chain> FindDead(const Module& m, const Framework& f, std::string& why) {
    static constexpr char kPrefix[] = ".?AVCFlowPlayerIsDead@";
    std::vector<cameraunlock::memory::Range> data = m.module.writable;
    data.insert(data.end(), m.module.readonly.begin(), m.module.readonly.end());
    std::set<std::string> classes;
    const std::vector<std::uintptr_t> names = Find(m.mem, data, {std::string_view(kPrefix, sizeof(kPrefix) - 1)}).front();
    for (const std::uintptr_t at : names) {
        std::string name;
        for (char c = 0; name.size() < 128 && m.mem.Read(at + name.size(), &c, 1) && c;) name.push_back(c);
        if (name.size() > 6 && name.compare(name.size() - 2, 2, "@@") == 0) classes.insert(name.substr(4, name.size() - 6));
    }
    if (classes.size() != 1) {
        why = std::to_string(classes.size()) + " RTTI classes named CFlowPlayerIsDead";
        return std::nullopt;
    }
    const std::uintptr_t vtable = RttiVtable(m.mem, m.module, *classes.begin(), why);
    if (!vtable) return std::nullopt;
    std::set<value::Step, bool (*)(const value::Step&, const value::Step&)> asks(
        [](const value::Step& a, const value::Step& b) {
            return std::tie(a.kind, a.offset) < std::tie(b.kind, b.offset);
        });
    for (const std::uintptr_t entry : VtableEntries(m.mem, m.module, vtable)) {
        const std::vector<Insn> insns = Straight(m, entry, 40);
        for (std::size_t k = 0; k < insns.size(); ++k) {
            const std::optional<MemRef> slot = BaseDisp(insns[k].h);
            if (!IndirectCall(insns[k].h) || !slot || slot->disp != static_cast<std::int32_t>(f.getClientActor)) continue;
            // After `test rax, rax; je`: `mov rcx, rax; call <IsDead>`, or the
            // actor's vtable read from rax and its slot called.
            int vtableReg = -1, slotReg = -1;
            std::int32_t slotDisp = 0;
            bool rcxActor = false;
            for (std::size_t j = k + 1; j < insns.size() && j < k + 8; ++j) {
                const Insn& i = insns[j];
                const hde64s& h = i.h;
                if (OneByte(h, 0xE8)) {
                    if (rcxActor && m.module.InCode(RelTarget(i)))
                        asks.insert({value::Step::Kind::Call, static_cast<std::uint32_t>(RelTarget(i) - m.base()), std::nullopt});
                    break;
                }
                if (IndirectCall(h)) {
                    const std::optional<MemRef> to = BaseDisp(h);
                    if (!rcxActor) break;
                    if (to && to->base == vtableReg && to->disp >= 0)
                        asks.insert({value::Step::Kind::VCall, static_cast<std::uint32_t>(to->disp), std::nullopt});
                    else if (h.modrm_mod == 3 && RmField(h) == slotReg && slotDisp >= 0)
                        asks.insert({value::Step::Kind::VCall, static_cast<std::uint32_t>(slotDisp), std::nullopt});
                    break;
                }
                // mov rcx, rax: the actor is the call's this.
                if (const auto mov = MovRegReg(h); mov && mov->first == kRcx) {
                    rcxActor = mov->second == kRax;
                    if (vtableReg == kRcx) vtableReg = -1;
                    continue;
                }
                if (LoadsFrom(h, RegField(h), kRax, 0)) {
                    if (RegField(h) == kRcx) rcxActor = false;
                    vtableReg = RegField(h);
                    continue;
                }
                if (h.rex_w && OneByte(h, 0x8B) && vtableReg >= 0) {
                    if (const std::optional<MemRef> from = BaseDisp(h); from && from->base == vtableReg) {
                        slotReg = RegField(h);
                        slotDisp = from->disp;
                        if (slotReg == kRcx) rcxActor = false;
                        continue;
                    }
                }
                const std::uint32_t written = Writes(h);
                if (written & (1u << kRcx)) rcxActor = false;
                if (vtableReg >= 0 && (written & (1u << vtableReg))) vtableReg = -1;
                if (slotReg >= 0 && (written & (1u << slotReg))) slotReg = -1;
                const bool branch = (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F);
                if (EndsStraightLine(h) && !branch) break;
            }
            break;
        }
    }
    if (asks.size() != 1) {
        why = std::to_string(asks.size()) + " ways the " + *classes.begin() + " node asks the client actor whether it is dead";
        return std::nullopt;
    }
    return value::Chain{static_cast<std::uint32_t>(f.global - m.base()),
                        {{value::Step::Kind::VCall, f.getClientActor, std::nullopt}, *asks.begin()}};
}

// The player's look IK blender, (CSkeletonPose of the character)+member:
// GetClientEntity, then GetCharacter(0), then GetISkeletonPose, then the
// look blender the pose holds.
namespace {

// A vtable entry walked from its start: its unwind part when the table has one
// starting there, otherwise (a leaf with no unwind entry) straight on to its
// first return or jump out; nothing when it does not decode.
std::optional<std::vector<Walked>> WalkEntry(const Module& m, std::uintptr_t fn) {
    cameraunlock::memory::Range part = m.map.PartAt(fn);
    if (part.begin != fn) {
        std::uintptr_t end = fn;
        for (const Insn& i : Straight(m, fn, 64)) {
            end = i.at + i.h.len;
            if (OneByte(i.h, 0xC3) || OneByte(i.h, 0xC2) || OneByte(i.h, 0xE9) || OneByte(i.h, 0xEB) ||
                (OneByte(i.h, 0xFF) && (i.h.modrm_reg == 4 || i.h.modrm_reg == 5)))
                break;
        }
        if (end == fn) return std::nullopt;
        part = {fn, end};
    }
    return Walk(m.code, part, EntryRegs());
}

// SetTarget(const Vec3&): the function reads its argument's first and third
// floats and stores twelve bytes into `this`, as a qword and a dword (both
// Kingdom Come games do so after checking each float is finite) or as three
// dwords. Setters of one float or of a Vec2 (SetPolarCoordinatesOffset) store
// less. An entry that reads its argument outside the twelve bytes of a Vec3 is
// handed something else: one in KCD1 loads two pointers out of its argument
// and stores a qword and a dword into `this` further on.
std::int32_t LoadWidth(const hde64s& h) {
    if (OneByte(h, 0x8B)) return h.rex_w ? 8 : h.p_66 ? 2 : 4;
    if (TwoByte(h, 0x10)) return h.p_rep == 0xF3 ? 4 : h.p_rep == 0xF2 ? 8 : 16;
    if (TwoByte(h, 0x28)) return 16;
    if (TwoByte(h, 0x7E) && h.p_rep == 0xF3) return 8;
    if (TwoByte(h, 0x6E)) return h.rex_w ? 8 : 4;
    if (TwoByte(h, 0xB7) || TwoByte(h, 0xBF)) return 2;
    return 1;
}

bool CopiesVec3(const std::vector<Walked>& walked) {
    bool first = false, third = false;
    std::map<std::int32_t, std::int32_t> stored;
    for (const Walked& w : walked) {
        const std::optional<MemRef> at = BaseDisp(w.insn.h);
        if (!at || at->base == kRsp) continue;
        const Sym& base = w.before[at->base];
        const std::optional<std::int32_t> width = StoreWidth(w.insn.h);
        if (width && base == ArgSym(kRcx)) stored[at->disp] = *width;
        else if (!width && !OneByte(w.insn.h, 0x8D) && base == ArgSym(kRdx)) {
            if (at->disp < 0 || at->disp + LoadWidth(w.insn.h) > 12) return false;
            if (at->disp == 0) first = true;
            if (at->disp == 8) third = true;
        }
    }
    if (!first || !third) return false;
    for (const auto& [disp, width] : stored) {
        const auto at = [&](std::int32_t d, std::int32_t w) {
            const auto it = stored.find(disp + d);
            return it != stored.end() && it->second == w;
        };
        if (width == 8 && at(8, 4)) return true;
        if (width == 4 && at(4, 4) && at(8, 4)) return true;
    }
    return false;
}

// Prepare(params): hands `this` and the params straight to a direct call,
// tests the bool it returns, and calls one of its own virtuals on `this`
// (KCD1 0x4AEFC4, KCD2 0x4BCC40, the virtual at +0x30).
bool PreparesThenSyncs(const std::vector<Walked>& walked) {
    for (std::size_t k = 0; k + 1 < walked.size(); ++k) {
        const Walked& w = walked[k];
        if (!OneByte(w.insn.h, 0xE8) || !(w.before[kRcx] == ArgSym(kRcx)) || !(w.before[kRdx] == ArgSym(kRdx))) continue;
        const hde64s& test = walked[k + 1].insn.h;
        if (!OneByte(test, 0x84) || test.modrm != 0xC0 || HasRex(test)) continue;
        for (std::size_t j = k + 2; j < walked.size(); ++j) {
            const Walked& v = walked[j];
            const std::optional<MemRef> at = BaseDisp(v.insn.h);
            if (IndirectCall(v.insn.h) && at && v.before[at->base] == ArgSym(kRcx).At(0) && v.before[kRcx] == ArgSym(kRcx))
                return true;
        }
    }
    return false;
}

}  // namespace

std::optional<LookIk> FindLookIk(const Module& m, const Framework& f, std::string& why) {
    if (!f.getClientEntity) {
        why = "the framework's GetClientEntity was not found (" + f.clientEntityWhy + ")";
        return std::nullopt;
    }
    // CCharInstance's constructor builds its CSkeletonPose in place at +K, and
    // GetISkeletonPose is `lea rax, [rcx+K]; ret` (KCD2 K 0x698, KCD1 0x2520,
    // both at +0x30, and its const overload folded into the next entry).
    std::string rttiWhy;
    const std::uintptr_t charVtable = RttiVtable(m.mem, m.module, "CCharInstance", rttiWhy);
    const std::uintptr_t poseVtable = charVtable ? RttiVtable(m.mem, m.module, "CSkeletonPose", rttiWhy) : 0;
    if (!poseVtable) {
        why = rttiWhy;
        return std::nullopt;
    }
    const std::set<std::uintptr_t> poseCtors = FunctionsTaking(m.code, m.map, poseVtable);
    std::set<std::int32_t> members;
    for (const std::uintptr_t ctor : FunctionsTaking(m.code, m.map, charVtable)) {
        std::set<int> self{kRcx};
        std::map<int, std::int32_t> inside;
        const std::optional<std::vector<Insn>> listed = Listing(m.code, m.map, ctor);
        if (!listed) {
            why = "the CCharInstance constructor at RVA " + Hex(ctor - m.base()) + " does not decode";
            return std::nullopt;
        }
        for (const Insn& insn : *listed) {
            const hde64s& h = insn.h;
            if (const auto mov = MovRegReg(h)) {
                if (self.count(mov->second)) self.insert(mov->first);
                else self.erase(mov->first);
                if (inside.count(mov->second)) inside[mov->first] = inside[mov->second];
                else inside.erase(mov->first);
                continue;
            }
            if (OneByte(h, 0x8D) && h.rex_w) {
                const std::optional<MemRef> src = BaseDisp(h);
                self.erase(RegField(h));
                if (src && self.count(src->base)) inside[RegField(h)] = src->disp;
                else inside.erase(RegField(h));
                continue;
            }
            if (OneByte(h, 0xE8)) {
                if (poseCtors.count(RelTarget(insn)) && inside.count(kRcx)) members.insert(inside[kRcx]);
                KillVolatile(self);
                KillVolatile(inside);
                continue;
            }
            if (IndirectCall(h)) {
                KillVolatile(self);
                KillVolatile(inside);
                continue;
            }
            EraseWritten(self, h);
            EraseWritten(inside, h);
        }
    }
    if (members.size() != 1) {
        why = std::to_string(members.size()) + " places CCharInstance's constructors build a CSkeletonPose";
        return std::nullopt;
    }
    const std::int32_t member = *members.begin();
    std::set<std::uint32_t> poseSlots;
    std::set<std::uintptr_t> poseGetters;
    const std::vector<std::uintptr_t> entries = VtableEntries(m.mem, m.module, charVtable);
    for (std::size_t k = 0; k < entries.size(); ++k) {
        const std::vector<Insn> insns = Straight(m, entries[k], 2);
        if (insns.size() == 2 && insns[0].h.rex_w && OneByte(insns[0].h, 0x8D) && RegField(insns[0].h) == kRax &&
            Is(BaseDisp(insns[0].h), kRcx, member) && OneByte(insns[1].h, 0xC3)) {
            poseSlots.insert(static_cast<std::uint32_t>(k * 8));
            poseGetters.insert(entries[k]);
        }
    }
    if (poseGetters.size() != 1) {
        why = std::to_string(poseGetters.size()) + " CCharInstance getters return its CSkeletonPose at +" + Hex(member);
        return std::nullopt;
    }
    const std::uint32_t poseSlot = *poseSlots.begin();

    // GetCharacter: the entity call given a small slot number whose result is
    // asked for its skeleton pose straight after; the slot most code makes
    // that call through, by a clear margin (KCD2 +0x328, KCD1 +0x2F0). The
    // entity slot asked for is the one those calls pass most (0 in both).
    std::map<std::uint32_t, int> votes;
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> asked;
    for (const Code& c : m.code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 17; i + 6 + 24 + 3 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if (p[0] != 0xFF || p[1] < 0x90 || p[1] > 0x97 || p[1] == 0x94 || U32(p + 2) < 0x100) continue;
            std::optional<std::uint32_t> slotArg;
            for (std::size_t j = i - 14; j + 2 <= i && !slotArg; ++j)
                if ((c.bytes[j] == 0x33 || c.bytes[j] == 0x31) && c.bytes[j + 1] == 0xD2 && (c.bytes[j - 1] & 0xF0) != 0x40)
                    slotArg = 0;
            for (std::size_t j = i - 17; j + 5 <= i && !slotArg; ++j)
                if (c.bytes[j] == 0xBA && U32(&c.bytes[j + 1]) <= 8) slotArg = U32(&c.bytes[j + 1]);
            if (!slotArg) continue;
            for (std::size_t k = i + 6; k <= i + 6 + 24; ++k) {
                const std::uint8_t* q = c.bytes.data() + k;
                if (q[0] == 0xFF && q[1] >= 0x50 && q[1] <= 0x57 && q[1] != 0x54 && poseSlots.count(q[2])) {
                    ++votes[U32(p + 2)];
                    ++asked[{U32(p + 2), *slotArg}];
                    break;
                }
            }
        }
    }
    const Tally<std::uint32_t> tally = Count(votes);
    if (tally.most < 8 || tally.most < 2 * tally.next) {
        why = "no entity slot is clearly GetCharacter (" + std::to_string(tally.most) + " calls through the most used, " +
              std::to_string(tally.next) + " through the next)";
        return std::nullopt;
    }
    const std::uint32_t character = tally.best;
    std::map<std::uint32_t, int> slotArgs;
    for (const auto& [key, count] : asked)
        if (key.first == character) slotArgs[key.second] = count;
    const Tally<std::uint32_t> slotTally = Count(slotArgs);
    if (slotTally.most < 2 * slotTally.next) {
        why = "the GetCharacter calls through +" + Hex(character) + " ask for no one entity slot most (" +
              std::to_string(slotTally.most) + " against " + std::to_string(slotTally.next) + ")";
        return std::nullopt;
    }

    // The look blender: the pose's member handed in as the modifier where the
    // pose registers it under "AnimationPoseModifier_PoseBlenderLook".
    std::set<std::int32_t> look;
    const char* kLook = "AnimationPoseModifier_PoseBlenderLook";
    const auto names = Strings(m.mem, m.module, {kLook});
    for (const std::uintptr_t s : names.at(kLook))
        for (const std::uintptr_t ref : LeasOf(m.code, s)) {
            const std::uint8_t* p = At(m.code, ref, 3);
            if (p[0] != 0x48 || ((p[2] >> 3) & 7) != kRcx) continue;
            std::optional<std::int32_t> handed;
            const std::optional<std::vector<Insn>> fn = FunctionOf(m, ref);
            if (!fn) {
                why = "the function naming " + std::string(kLook) + " at RVA " + Hex(ref - m.base()) + " does not decode";
                return std::nullopt;
            }
            for (const Insn& insn : *fn) {
                if (insn.at < ref - 0x18 || insn.at >= ref) continue;
                const std::optional<MemRef> src = BaseDisp(insn.h);
                if (insn.h.rex_w && OneByte(insn.h, 0x8D) && RegField(insn.h) == kRdx && src && src->base != kRsp)
                    handed = src->disp;
            }
            if (handed) look.insert(*handed);
        }
    if (look.size() != 1) {
        why = std::to_string(look.size()) + " pose members are registered as the look blender";
        return std::nullopt;
    }
    const std::uintptr_t blenderVtable = RttiVtable(m.mem, m.module, "CPoseBlenderLook", why);
    if (!blenderVtable) return std::nullopt;
    const std::vector<std::uintptr_t> blender = VtableEntries(m.mem, m.module, blenderVtable);
    std::vector<std::size_t> setTargets, prepares;
    for (std::size_t k = 0; k < blender.size(); ++k) {
        const std::optional<std::vector<Walked>> walked = WalkEntry(m, blender[k]);
        if (!walked) continue;
        if (CopiesVec3(*walked)) setTargets.push_back(k);
    }
    if (setTargets.size() != 1) {
        why = std::to_string(setTargets.size()) + " of CPoseBlenderLook's vtable entries copy a Vec3 from their argument "
              "into the blender (SetTarget)";
        return std::nullopt;
    }
    for (std::size_t k = 0; k < setTargets.front(); ++k) {
        const std::optional<std::vector<Walked>> walked = WalkEntry(m, blender[k]);
        if (walked && PreparesThenSyncs(*walked)) prepares.push_back(k);
    }
    if (prepares.size() != 1) {
        why = std::to_string(prepares.size()) + " of CPoseBlenderLook's vtable entries ahead of SetTarget pass their "
              "arguments to a call, test its bool and call one of their own virtuals on false (Prepare)";
        return std::nullopt;
    }
    return LookIk{value::Chain{static_cast<std::uint32_t>(f.global - m.base()),
                               {{value::Step::Kind::VCall, *f.getClientEntity, std::nullopt},
                                {value::Step::Kind::VCall, character, static_cast<std::int64_t>(slotTally.best)},
                                {value::Step::Kind::VCall, poseSlot, std::nullopt},
                                {value::Step::Kind::Read, static_cast<std::uint32_t>(*look.begin()), std::nullopt}}},
                  static_cast<std::uint32_t>(blender[prepares.front()] - m.base()),
                  static_cast<std::uint32_t>(blender[setTargets.front()] - m.base()),
                  static_cast<std::uint32_t>(prepares.front() * 8),
                  static_cast<std::uint32_t>(setTargets.front() * 8)};
}

}  // namespace uht::cry
