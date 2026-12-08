// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The game's own values a profile reads: the player and its inventory, the
// torch, the sights, the pause and the Redux games' level name.

#include <cstdio>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "discovery.h"

namespace uht::four_a {

namespace insn = cameraunlock::memory::x64::insn;
using namespace shape;

bool WalkTorchAccessor(const Image& img, const Analysis& an, PlayerWalk& w, Fail& fail) {
    std::uint32_t fn = 0, text = 0;
    if (!FunctionReferencing(img, an, "!G entity_players_torch: player is absent", fn, text, fail)) return false;
    const Insns& code = an.Function(fn);
    Walk walk(code);
    const char* where = "the entity_players_torch accessor";
    const Insn* in = walk.Next([](const Insn& i) { return insn::IsMovRegFromMem(i, insn::kRax) && i.IsRipRelative(); });
    if (!in || !img.Data().Contains(in->RipTarget(), 8)) return fail("%s at %s loads no static into rax", where, Hex(fn).c_str());
    w.root = in->RipTarget();
    in = walk.Next([](const Insn& i) { return insn::IsMovRegFromMem(i, insn::kRcx) && i.IsMem(insn::kRax) && i.disp > 0; });
    if (!in) return fail("%s reads no field of the static's object", where);
    w.holderList = in->disp;
    in = walk.Next([](const Insn& i) {
        return (IsAddImm(i, insn::kRcx) && i.imm > 0) || (i.opcode == 0x8D && i.rex_w && i.IsMem(insn::kRcx) && i.disp > 0);
    });
    if (!in) return fail("%s steps to no holder", where);
    w.holder = in->opcode == 0x8D ? in->disp : in->imm;
    in = walk.Next([](const Insn& i) {
        return (IsAddImm(i, insn::kRcx) && i.imm < 0) || (insn::IsLea(i, insn::kRcx) && i.index == Insn::kNone && i.disp < 0);
    });
    if (!in) return fail("%s backs up to no player", where);
    w.playerAt = in->opcode == 0x8D ? in->disp : in->imm;
    in = walk.Next([](const Insn& i) { return IsCallThrough(i, insn::kRax); });
    if (!in || in->disp <= 0) return fail("%s makes no virtual cast to the player", where);
    w.playerCast = static_cast<std::uint32_t>(in->disp);
    if (!walk.Next([text](const Insn& i) { return insn::IsLea(i, insn::kRcx) && i.IsRipRelative() && i.RipTarget() == text; }))
        return fail("%s never logs its own string", where);
    in = walk.Next([](const Insn& i) {
        return insn::IsMovRegFromMem(i, insn::kRcx) && i.base != Insn::kRip && i.base != insn::kRsp && i.index == Insn::kNone && i.disp > 0;
    });
    if (!in) return fail("%s reads no inventory off the player", where);
    w.inventory = in->disp;
    in = walk.Next([](const Insn& i) { return i.opcode == 0xB2 && !i.rex_b && i.has_imm; });
    if (!in) return fail("%s asks for no inventory slot", where);
    w.torchSlot = static_cast<std::uint8_t>(in->imm);
    if (!walk.Next([](const Insn& i) { return IsCallThrough(i, insn::kRax); })) return fail("%s fetches no component", where);
    in = walk.Next([](const Insn& i) { return IsCallThrough(i, insn::kRdx); });
    if (!in || in->disp <= 0) return fail("%s makes no virtual cast of the component", where);
    w.componentCast = static_cast<std::uint32_t>(in->disp);
    in = walk.Next([](const Insn& i) { return insn::IsLea(i, insn::kRcx) && i.IsMem(insn::kRax) && i.disp > 0; });
    if (!in) return fail("%s reads no torch holder off the component", where);
    w.torchHolder = in->disp;
    return true;
}

namespace {

// The inventory's slot fetch, the one function that clears a table of slots
// while a short on the inventory reads zero:
//   lea r8, [R + a] ... cmp word [r8 + b], 0 ; jne ; lea rcx, [R + table] ; xor edx, edx ; mov r8d, size
// The short at a + b is what the profile checks, and slot n sits at table + 8n.
struct SlotTable {
    std::int64_t guard = 0, table = 0, size = 0;
};

bool FindSlotTable(const Image& img, const Analysis& an, SlotTable& out, Fail& fail) {
    const std::uint8_t cmpWordR8[] = {0x66, 0x41, 0x83, 0x78};
    std::map<std::uint32_t, SlotTable> found;
    for (const std::uint32_t at : img.Find(img.Text(), cmpWordR8, sizeof(cmpWordR8))) {
        if (!img.Has(at + 5, 1) || img.U8(at + 5) != 0) continue;
        const std::uint32_t fn = an.PrimaryOf(at);
        if (!fn) continue;
        const Insns& code = an.Function(fn);
        const std::size_t k = Analysis::IndexOf(code, at);
        if (k == SIZE_MAX || k + 5 >= code.size()) continue;
        int base = Insn::kNone;
        std::int64_t a = 0;
        for (std::size_t j = k; j-- > 0 && k - j <= 6;)
            if (code[j].opcode == 0x8D && code[j].rex_w && code[j].reg == 8 && code[j].HasMemory() && code[j].index == Insn::kNone &&
                code[j].base != Insn::kRip) {
                base = code[j].base;
                a = code[j].disp;
                break;
            }
        if (base == Insn::kNone) continue;
        const Insn &jne = code[k + 1], &lea = code[k + 2], &xorEdx = code[k + 3], &size = code[k + 4];
        const bool isJne = jne.opcode == 0x75 || (jne.opcode == 0x0F && jne.opcode2 == 0x85);
        if (!isJne || !insn::IsLea(lea, insn::kRcx) || !lea.IsMem(base) || lea.disp <= 0) continue;
        if (!(xorEdx.opcode == 0x33 && xorEdx.mod == 3 && xorEdx.reg == insn::kRdx && xorEdx.rm == insn::kRdx)) continue;
        if (!(size.opcode == 0xB8 && size.rex_b && !size.rex_w && size.has_imm && size.imm > 0)) continue;
        found[fn] = {a + code[k].disp, lea.disp, size.imm};
    }
    if (found.size() != 1) {
        std::vector<std::uint32_t> fns;
        for (const auto& [fn, t] : found) fns.push_back(fn);
        return fail("%zu functions clear a slot table under a short's guard, not one:%s", found.size(), HexList(fns).c_str());
    }
    out = found.begin()->second;
    return true;
}

// The weapon's aim state: the engine's aim-state condition tests it as
// `test [condition + mask], 1 << state`, in the one function that also reaches
// the weapon through the torch accessor's player cast, the inventory and the
// inventory's active-weapon fetch.
struct AimState {
    std::int64_t offset = 0;
    std::uint32_t weaponCast = 0;  // the vtable slot that casts a slot's item to its weapon
    std::int64_t mask = 0;         // the condition's byte of aim states
    std::uint32_t fetch = 0;       // the inventory's active-weapon fetch
};

bool FindAimState(const Image& img, const Analysis& an, const PlayerWalk& w, AimState& out, Fail& fail) {
    const std::uint8_t shlAlCl[] = {0xB8, 0x01, 0x00, 0x00, 0x00, 0xD2, 0xE0};
    std::set<std::tuple<std::int64_t, std::uint32_t, std::int64_t, std::uint32_t>> found;
    for (const std::uint32_t at : img.Find(img.Text(), shlAlCl, sizeof(shlAlCl))) {
        if (at < 6 || img.U8(at - 6) != 0x8A) continue;
        const std::uint8_t modrm = img.U8(at - 5);
        if ((modrm & 0xF8) != 0x88 || (modrm & 7) == 4) continue;  // mov cl, [reg + disp32], no SIB
        const std::uint32_t fn = an.PrimaryOf(at);
        if (!fn) continue;
        const Insns& code = an.Function(fn);
        const std::size_t test = Analysis::IndexOf(code, at + sizeof(shlAlCl));
        if (test == SIZE_MAX) continue;
        const Insn& t = code[test];
        if (!(t.opcode == 0x84 && t.reg == 0 && t.HasMemory() && t.base != Insn::kRip && t.index == Insn::kNone)) continue;  // test [reg + disp], al
        std::uint32_t fetch = 0;
        for (std::size_t k = 0; k < code.size() && !fetch; ++k) {
            if (!IsCallThrough(code[k], insn::kRax) || code[k].disp != w.playerCast) continue;
            for (std::size_t j = k + 1; j < code.size() && j <= k + 4 && !fetch; ++j) {
                if (!(insn::IsMovRegFromMem(code[j], insn::kRcx) && code[j].IsMem(insn::kRax) && code[j].disp == w.inventory)) continue;
                for (std::size_t c = j + 1; c < code.size() && c <= j + 4 && !fetch; ++c)
                    if (code[c].opcode == 0xE8 && code[c].relative) fetch = code[c].target;
            }
        }
        if (!fetch) continue;
        // The fetch ends `jmp [vtable + n]` on the slot's item: the item's own
        // cast to the weapon, which on the original build backs up 0x580.
        std::set<std::uint32_t> casts;
        for (const Insn& i : an.Body(fetch))
            if (i.opcode == 0xFF && i.has_modrm && i.reg == 4 && i.HasMemory() && i.base != Insn::kRip && i.index == Insn::kNone && i.disp > 0)
                casts.insert(static_cast<std::uint32_t>(i.disp));
        if (casts.size() == 1) found.insert({static_cast<std::int32_t>(img.U32(at - 4)), *casts.begin(), t.disp, fetch});
    }
    if (found.size() != 1)
        return fail("%zu aim states are tested as a mask on a weapon cast out of the player's inventory, not one", found.size());
    const auto& [offset, weaponCast, mask, fetch] = *found.begin();
    out = {offset, weaponCast, mask, fetch};
    return true;
}

// The Redux games' pause flag (1 in the pause menu and a load, 0 in play and
// the main menu in .data snapshots of Metro 2033 Redux, 2026-11-08): the one
// function that logs "~~~> PUSH PAUSE" and stores 1 into a byte of its own
// first argument, whose callers all hand
// it the same static (the engine): `mov rdi, rcx ... mov byte [rdi + d], 1`
// and `lea rcx, [rip + engine] ; call/jmp pusher`.
bool FindPausePusher(const Image& img, const Analysis& an, std::uint32_t text, std::uint32_t& out, Fail& fail) {
    std::set<std::pair<std::uint32_t, std::int64_t>> pushers;  // function, flag field
    for (const std::uint32_t f : FunctionsReading(an, text)) {
        bool own[16] = {};
        own[insn::kRcx] = true;
        for (const Insn& in : an.Function(f)) {
            if (in.opcode == 0xC6 && in.has_modrm && in.reg == 0 && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                own[in.base] && in.imm == 1 && in.disp > 0) {
                pushers.insert({f, in.disp});
                break;
            }
            int to = -1;
            const int dst = insn::RegRegDst(in);
            if (dst != Insn::kNone && in.rex_w)
                for (int src = 0; src < 16; ++src)
                    if (own[src] && insn::IsMovRegReg(in, dst, src)) to = dst;
            const std::uint8_t* bytes = img.At(in.rva);
            for (int r = 0; r < 16; ++r)
                if (MayWrite(bytes, in, r)) own[r] = false;
            if (to >= 0) own[to] = true;
        }
    }
    if (pushers.size() != 1) return fail("%zu PUSH PAUSE functions store 1 into their own object, not one", pushers.size());
    const auto [pusher, field] = *pushers.begin();
    std::set<std::uint32_t> engines;
    for (const auto& ref : an.RelTo(pusher)) {
        std::uint32_t at = 0;
        if (RcxAtSite(an, ref.site, at) == RcxAt::Static) engines.insert(at);
        else return fail("the PUSH PAUSE function at %s is called at %s without a static in rcx", Hex(pusher).c_str(), Hex(ref.site).c_str());
    }
    if (engines.size() != 1) return fail("the PUSH PAUSE function at %s is handed %zu statics, not one", Hex(pusher).c_str(), engines.size());
    out = *engines.begin() + static_cast<std::uint32_t>(field);
    if (!img.Data().Contains(out)) return fail("the pause flag at %s is not in .data", Hex(out).c_str());
    return true;
}

// The engine's pause flag: every "~~~> PUSH PAUSE" on the engine's own object
// ends `mov dl, 1 ; lea rcx, [rip + engine] ; jmp set_paused`, and set_paused
// stores dl into the object first. A build with no such setter is looked at
// for the Redux games' shape (FindPausePusher).
bool FindPauseFlag(const Image& img, const Analysis& an, std::uint32_t& out, Fail& fail) {
    std::uint32_t text = 0;
    if (!StringOnce(img, "~~~> PUSH PAUSE - REASON [%s]", text, fail)) return false;
    std::set<std::pair<std::uint32_t, std::uint32_t>> pairs;  // engine object, setter
    for (const std::uint32_t f : FunctionsReading(an, text)) {
        const Insns& code = an.Function(f);
        for (std::size_t k = 0; k + 2 < code.size(); ++k) {
            const Insn &dl = code[k], &lea = code[k + 1];
            if (!(dl.opcode == 0xB2 && !dl.rex_b && dl.imm == 1 && insn::IsLea(lea, insn::kRcx) && lea.IsRipRelative())) continue;
            for (std::size_t j = k + 2; j < code.size() && j <= k + 6; ++j)
                if (code[j].opcode == 0xE9 && code[j].relative && an.IsFunctionStart(code[j].target)) {
                    pairs.insert({lea.RipTarget(), code[j].target});
                    break;
                }
        }
    }
    if (pairs.empty()) {
        std::string why;
        Fail pusherFail(why);
        if (FindPausePusher(img, an, text, out, pusherFail)) return true;
        return fail("no PUSH PAUSE hands the engine's own object to the pause setter, and %s", why.c_str());
    }
    std::set<std::uint32_t> objects, setters;
    for (const auto& [o, s] : pairs) objects.insert(o), setters.insert(s);
    if (objects.size() != 1 || setters.size() != 1)
        return fail("PUSH PAUSE hands %zu objects to %zu setters, not one to one", objects.size(), setters.size());
    const Insns code = an.Body(*setters.begin());
    for (std::size_t k = 0; k < code.size() && k < 8; ++k)
        if (code[k].opcode == 0x88 && code[k].reg == insn::kRdx && code[k].IsMem(insn::kRcx) && code[k].disp > 0) {
            out = *objects.begin() + static_cast<std::uint32_t>(code[k].disp);
            if (!img.Data().Contains(out)) return fail("the pause flag at %s is not in .data", Hex(out).c_str());
            return true;
        }
    return fail("the pause setter at %s stores no flag into the engine's object", Hex(*setters.begin()).c_str());
}


// The Redux games' player: the save code finds it as
//   mov rax, [rip + game] ; mov rcx, [rax + player] ... mov rax, [rcx] ; call [rax + cast]
// and refuses a dead one with comiss xmm, [rax + health] before it logs
// "! failed to save player - he's dead". The call is the player's own virtual
// cast: on the 2026 Steam build it answers `mov rax, rcx ; ret` for the object
// at [game + 0x38], whose position is the player's, in play and in the main
// menu's scene alike (read in the running 2033 Redux, 2026-11-08).
struct SavedPlayer {
    std::uint32_t root = 0;
    std::int64_t player = 0;
    std::uint32_t cast = 0;
    std::int64_t health = 0;
};

bool FindSavedPlayer(const Image& img, const Analysis& an, SavedPlayer& out, Fail& fail) {
    std::uint32_t fn = 0, absent = 0, dead = 0, deadFn = 0;
    if (!FunctionReferencing(img, an, "! failed to save player - there's no player on level", fn, absent, fail)) return false;
    if (!FunctionReferencing(img, an, "! failed to save player - he's dead", deadFn, dead, fail)) return false;
    if (deadFn != fn) return fail("the save code's two player messages are in two functions");
    const Insns& code = an.Function(fn);
    std::set<std::tuple<std::uint32_t, std::int64_t, std::uint32_t, std::int64_t>> found;
    for (std::size_t k = 0; k + 1 < code.size(); ++k) {
        const Insn& root = code[k];
        if (!(insn::IsMovRegFromMem(root, insn::kRax) && root.IsRipRelative() && img.Data().Contains(root.RipTarget(), 8))) continue;
        const Insn& player = code[k + 1];
        if (!(insn::IsMovRegFromMem(player, insn::kRcx) && player.IsMem(insn::kRax) && player.disp > 0)) continue;
        std::size_t c = k + 2;
        for (; c < code.size() && c <= k + 6 && !IsCallThrough(code[c], insn::kRax); ++c) {}
        if (c >= code.size() || c > k + 6 || code[c].disp <= 0 || !insn::IsMovRegFromMem(code[c - 1], insn::kRax) || !code[c - 1].IsMem(insn::kRcx) ||
            code[c - 1].disp != 0)
            continue;
        // rcx is still the player when its vtable is read.
        bool playerKept = true;
        for (std::size_t j = k + 2; j + 1 < c; ++j) playerKept = playerKept && !MayWrite(img.At(code[j].rva), code[j], insn::kRcx);
        if (!playerKept) continue;
        for (std::size_t h = c + 1; h < code.size() && h <= c + 8; ++h) {
            if (!(insn::IsTwoByte(code[h], 0x2F) && code[h].IsMem(insn::kRax) && code[h].disp > 0)) {
                if (MayWrite(img.At(code[h].rva), code[h], insn::kRax)) break;  // rax is no longer the player
                continue;
            }
            bool logsDead = false;
            for (std::size_t d = h + 1; d < code.size() && d <= h + 4; ++d)
                logsDead = logsDead || (insn::IsLea(code[d], insn::kRcx) && code[d].IsRipRelative() && code[d].RipTarget() == dead);
            if (logsDead) found.insert({root.RipTarget(), player.disp, static_cast<std::uint32_t>(code[c].disp), code[h].disp});
            break;
        }
    }
    if (found.size() != 1) return fail("the save code finds its player %zu ways, not one", found.size());
    const auto& [root, player, cast, health] = *found.begin();
    out = {root, player, cast, health};
    return true;
}

}  // namespace

bool FindHandSlots(const Image& img, const Analysis& an, std::uint32_t fetch, std::vector<std::uint8_t>& out, Fail& fail) {
    std::uint32_t slots = 0;
    for (const Insn& in : an.Body(fetch))
        if (insn::IsCall(in)) {
            slots = in.target;
            break;
        }
    if (!slots) return fail("the active-weapon fetch at %s calls nothing directly", Hex(fetch).c_str());
    const Insns& code = an.Function(slots);
    // The numbers known in each register, carried along the code: a forward
    // branch hands its state to its target, where it must agree with every
    // other way in, and the target of a backward branch knows nothing.
    struct Known {
        std::int64_t value[16] = {};
        bool is[16] = {};
    };
    const auto isJcc = [](const Insn& i) { return i.relative && ((i.opcode >= 0x70 && i.opcode <= 0x7F) || (i.opcode == 0x0F && i.opcode2 >= 0x80 && i.opcode2 <= 0x8F)); };
    const auto isJmp = [](const Insn& i) { return i.relative && (i.opcode == 0xE9 || i.opcode == 0xEB); };
    std::set<std::uint32_t> backTargets;
    for (const Insn& in : code)
        if ((isJcc(in) || isJmp(in)) && in.target <= in.rva) backTargets.insert(in.target);
    std::map<std::uint32_t, std::vector<Known>> ways;
    Known state;
    bool fallsIn = true;
    const auto meet = [](Known& a, const Known& b) {
        for (int r = 0; r < 16; ++r) a.is[r] = a.is[r] && b.is[r] && a.value[r] == b.value[r];
    };
    std::set<std::vector<std::uint8_t>> found;
    const auto isJbe = [](const Insn& i) { return i.relative && (i.opcode == 0x76 || (i.opcode == 0x0F && i.opcode2 == 0x86)); };
    const auto isJe = [](const Insn& i) { return i.relative && (i.opcode == 0x74 || (i.opcode == 0x0F && i.opcode2 == 0x84)); };
    // A byte register operand names r unless it is 4..7 with no REX, which is ah..bh.
    const auto byteReg = [](const Insn& i, int r) { return i.rex || r < 4 ? r : -1; };
    for (std::size_t k = 0; k < code.size(); ++k) {
        const Insn& lea = code[k];
        if (const auto it = ways.find(lea.rva); it != ways.end()) {
            std::size_t w = 0;
            if (!fallsIn) state = it->second[w++];
            for (; w < it->second.size(); ++w) meet(state, it->second[w]);
        } else if (!fallsIn) {
            state = {};
        }
        if (backTargets.count(lea.rva)) state = {};
        const std::int64_t* known = state.value;
        const bool* isKnown = state.is;
        if (k + 4 < code.size() && lea.opcode == 0x8D && lea.HasMemory() && !lea.rex_w && lea.base >= 0 && lea.base < 4 && lea.index == Insn::kNone &&
            lea.disp < 0) {
            const Insn &cmp = code[k + 1], &jbe = code[k + 2], &cmpOther = code[k + 3], &je = code[k + 4];
            std::int64_t span = -1;
            if (cmp.opcode == 0x3C && lea.reg == 0) span = cmp.imm;
            else if (cmp.opcode == 0x80 && cmp.mod == 3 && cmp.reg == 7 && byteReg(cmp, cmp.rm) == lea.reg) span = cmp.imm;
            else if (cmp.mod == 3 && (cmp.opcode == 0x38 || cmp.opcode == 0x3A)) {
                const int dst = byteReg(cmp, cmp.opcode == 0x3A ? cmp.reg : cmp.rm), src = byteReg(cmp, cmp.opcode == 0x3A ? cmp.rm : cmp.reg);
                if (dst == lea.reg && src >= 0 && isKnown[src]) span = known[src];
            }
            if (span >= 0 && span < 0x20 && -lea.disp + span <= 0xFF && isJbe(jbe) && cmpOther.opcode == 0x80 && cmpOther.mod == 3 &&
                cmpOther.reg == 7 && byteReg(cmpOther, cmpOther.rm) == lea.base && isJe(je) && je.target == jbe.target) {
                std::set<std::uint8_t> s;
                for (std::int64_t v = -lea.disp; v <= -lea.disp + span; ++v) s.insert(static_cast<std::uint8_t>(v));
                s.insert(static_cast<std::uint8_t>(cmpOther.imm));
                found.insert({s.begin(), s.end()});
            }
        }
        const std::uint8_t* bytes = img.At(lea.rva);
        std::int64_t value = 0;
        int set = -1;
        if ((lea.opcode == 0x31 || lea.opcode == 0x33) && lea.mod == 3 && lea.reg == lea.rm) set = lea.reg, value = 0;
        else if (lea.opcode >= 0xB8 && lea.opcode <= 0xBF && !lea.rex_w)
            set = (lea.opcode & 7) | (lea.rex_b ? 8 : 0), value = static_cast<std::uint32_t>(lea.imm);
        else if (lea.opcode == 0x8D && lea.HasMemory() && lea.base >= 0 && lea.base < 16 && lea.index == Insn::kNone && isKnown[lea.base])
            set = lea.reg, value = known[lea.base] + lea.disp;
        for (int r = 0; r < 16; ++r)
            if (MayWrite(bytes, lea, r)) state.is[r] = false;
        if (set >= 0) {
            state.value[set] = value;
            state.is[set] = true;
        }
        if ((isJcc(lea) || isJmp(lea)) && lea.target > lea.rva) ways[lea.target].push_back(state);
        fallsIn = !isJmp(lea) && !insn::IsRet(lea) && !(lea.opcode == 0xFF && lea.has_modrm && lea.reg == 4);
    }
    if (found.size() != 1)
        return fail("the active-weapon fetch's slot fetch at %s lets through %zu sets of hand slots, not one", Hex(slots).c_str(), found.size());
    out = *found.begin();
    return true;
}

bool FindLevelName(const Image& img, const Analysis& an, std::uint32_t game, LevelName& out, Fail& fail) {
    std::uint32_t registrar = 0, text = 0;
    if (!FunctionReferencing(img, an, "main_menu_handler", registrar, text, fail)) return false;
    const Insns& code = an.Function(registrar);
    std::set<std::uint32_t> handlers;
    for (std::size_t k = 0; k < code.size(); ++k) {
        if (!(code[k].opcode == 0x8D && code[k].IsRipRelative() && code[k].RipTarget() == text)) continue;
        for (std::size_t j = k; j-- > 0 && k - j <= 8;)
            if (code[j].opcode == 0x8D && code[j].IsRipRelative() && an.IsFunctionStart(code[j].RipTarget())) {
                handlers.insert(code[j].RipTarget());
                break;
            }
    }
    if (handlers.size() != 1) return fail("\"main_menu_handler\" is registered with %zu handlers, not one", handlers.size());
    const Insns& handler = an.Function(*handlers.begin());
    std::set<std::pair<std::int64_t, std::int64_t>> found;
    for (std::size_t k = 0; k < handler.size(); ++k) {
        const Insn& load = handler[k];
        if (!(insn::IsMovRegFromMem(load, insn::kRax) && load.IsRipRelative() && load.RipTarget() == game)) continue;
        std::size_t f = k + 1;
        for (; f < handler.size() && f <= k + 3; ++f)
            if (insn::IsMovRegFromMem(handler[f], insn::kRax) && handler[f].IsMem(insn::kRax) && handler[f].disp > 0) break;
        if (f >= handler.size() || f > k + 3) continue;
        for (std::size_t c = f + 1; c < handler.size() && c <= f + 8; ++c) {
            const Insn& in = handler[c];
            if (in.opcode == 0x8D && in.rex_w && in.IsMem(insn::kRax) && in.disp >= 4) {
                found.insert({handler[f].disp, in.disp - 4});
                break;
            }
            if (MayWrite(img.At(in.rva), in, insn::kRax)) break;
        }
    }
    if (found.size() != 1)
        return fail("the main menu's handler at %s reads the level's name off the game %zu ways, not one", Hex(*handlers.begin()).c_str(),
                    found.size());
    out = {found.begin()->first, found.begin()->second};
    return true;
}

bool FindAimBit(const Image& img, const Analysis& an, AimBit& out, Fail& fail) {
    const auto isShl = [](const Insn& in) { return in.opcode == 0xC1 && in.opsize16 && in.has_modrm && in.mod == 3 && (in.reg & 7) == 4 && in.has_imm; };
    std::set<std::int64_t> found;
    std::set<std::uint32_t> fns;
    for (std::uint32_t at = img.Text().rva; at + 3 <= img.Text().rva + img.Text().size; ++at) {
        if (img.U8(at) != 0xC1 || (img.U8(at + 1) & 0xF8) != 0xE0 || img.U8(at + 2) != 0x0A) continue;
        if (const std::uint32_t fn = an.PrimaryOf(at)) fns.insert(fn);
    }
    for (const std::uint32_t fn : fns) {
        const Insns& code = an.Function(fn);
        for (std::size_t k = 0; k + 1 < code.size(); ++k) {
            const Insn& shl = code[k];
            if (!isShl(shl) || shl.imm != kAimShift) continue;
            const Insn& orIn = code[k + 1];
            if (!(orIn.opsize16 && orIn.has_modrm && orIn.mod == 3 && (orIn.opcode == 0x0B || orIn.opcode == 0x09))) continue;
            const int into = orIn.opcode == 0x0B ? orIn.reg : orIn.rm;
            const int other = orIn.opcode == 0x0B ? orIn.rm : orIn.reg;
            if (into != shl.rm || other == shl.rm) continue;
            std::set<int> bits;
            for (std::size_t j = k; j-- > 0 && k - j <= 12;) {
                const Insn& a = code[j];
                if (a.opcode == 0x83 && a.opsize16 && a.has_modrm && a.mod == 3 && (a.reg & 7) == 4 && a.imm == 1) bits.insert(a.rm);
            }
            if (bits.size() < 3) continue;
            for (std::size_t j = k; j-- > 0;) {
                const Insn& w = code[j];
                if (insn::IsTwoByte(w, 0xB7) && w.HasMemory() && w.reg == other) {
                    if (w.base != Insn::kRip && w.base != insn::kRsp && w.index == Insn::kNone && w.disp > 0)
                        found.insert(w.disp);
                    break;
                }
                // An AND or OR into the word's register (`and si, ax ; or si, bp` on
                // the 2026 Steam build) keeps its other bits; any other write ends the trail.
                const bool regForm = w.has_modrm && w.mod == 3 &&
                                     (((w.opcode == 0x23 || w.opcode == 0x0B) && w.reg == other) || ((w.opcode == 0x21 || w.opcode == 0x09) && w.rm == other));
                const bool immForm = (w.opcode == 0x81 || w.opcode == 0x83) && w.has_modrm && w.mod == 3 && w.rm == other &&
                                     ((w.reg & 7) == 4 || (w.reg & 7) == 1);
                if (!(w.opsize16 && (regForm || immForm)) && MayWrite(img.At(w.rva), w, other)) break;
            }
        }
    }
    if (found.size() != 1) return fail("%zu words take three virtual answers packed above a shift of 10, not one", found.size());
    out = {*found.begin()};
    return true;
}

// The aim states the engine's "aiming" condition stands for. Its loader names
// the field "aiming", then ORs a mask of states into the condition's byte at
// +`mask`, the one its evaluator tests (FindAimState). What counts is an OR
// into a byte at +`mask` off any register, straight into memory or into a
// register last loaded from there: the first after the name, before a jmp or
// ret or the next thing the loader reads out of .rdata.
bool DiscoverAimingStates(const Image& img, const Analysis& an, std::int64_t mask, std::vector<std::uint64_t>& out, Fail& fail) {
    const char text[] = "aiming";
    std::vector<std::uint32_t> names;
    for (const std::uint32_t at : img.Find(img.Rdata(), text, sizeof(text)))
        if (img.U8(at - 1) == 0) names.push_back(at);
    if (names.size() != 1) return fail("the string \"aiming\" is in .rdata %zu times, not once", names.size());
    const auto atMask = [&](const Insn& in) { return in.HasMemory() && in.base != Insn::kRip && in.index == Insn::kNone && in.disp == mask; };
    std::set<std::int64_t> masks;
    for (const auto& ref : an.RipTo(names[0])) {
        const Insns& code = an.Function(an.PrimaryOf(ref.site));
        const std::size_t k = Analysis::IndexOf(code, ref.site);
        int loaded = Insn::kNone;
        for (std::size_t j = k + 1; j < code.size() && j <= k + 24; ++j) {
            const Insn& in = code[j];
            const bool call = IsAnyCall(in);
            if (LeavesLine(in) && !call) break;
            if (in.IsRipRelative() && img.Rdata().Contains(in.RipTarget())) break;
            const bool orAcc = (in.opcode == 0x0C || in.opcode == 0x0D) && in.has_imm;
            const bool orGroup = (in.opcode == 0x80 || in.opcode == 0x81 || in.opcode == 0x83) && in.has_modrm && in.reg == 1 && in.has_imm;
            const std::uint8_t* bytes = img.At(in.rva);
            const int into = orAcc ? insn::kRax : orGroup && in.mod == 3 && !(in.opcode == 0x80 && HighByte(bytes, in, in.rm)) ? in.rm : Insn::kNone;
            if ((in.opcode == 0x80 && orGroup && atMask(in)) || (into != Insn::kNone && into == loaded)) {
                masks.insert(in.opcode == 0x0C || in.opcode == 0x80 ? in.imm & 0xFF : in.imm);
                break;
            }
            if (loaded != Insn::kNone && MayWrite(bytes, in, loaded)) loaded = Insn::kNone;
            const bool byteLoad = in.opcode == 0x8A && !HighByte(bytes, in, in.reg);
            const bool zeroExtend = in.opcode == 0x0F && in.opcode2 == 0xB6 && !in.vex;
            if ((byteLoad || zeroExtend) && atMask(in)) loaded = in.reg;
        }
    }
    if (masks.size() != 1)
        return fail("the \"aiming\" condition ORs %zu masks into the byte at +%s its evaluator tests, not one", masks.size(),
                    Hex(static_cast<std::uint32_t>(mask)).c_str());
    const std::int64_t bits = *masks.begin();
    if (bits == 0) return fail("the \"aiming\" condition's mask holds no aim state");
    if (bits < 0 || bits > 0xFF) return fail("the \"aiming\" condition's mask %lld is wider than the byte its evaluator tests", static_cast<long long>(bits));
    for (int b = 0; b < 8; ++b)
        if (bits >> b & 1) out.push_back(static_cast<std::uint64_t>(b));
    return true;
}

std::string Describe(const values::Chain& c) {
    const auto signedHex = [](std::int64_t v) { return (v < 0 ? "-" : "+") + Hex(static_cast<std::uint32_t>(v < 0 ? -v : v)); };
    std::string out = "root " + Hex(c.root);
    for (const std::int64_t h : c.hops) out += " " + signedHex(h);
    static const char* widths[] = {"u8", "u16", "u32", "u64"};
    out += std::string(" as ") + widths[static_cast<int>(c.width)];
    for (const values::Cast& k : c.casts)
        out += ", cast " + std::to_string(k.object) + " at " + signedHex(k.at) + " through vtable " + Hex(k.slot);
    for (const values::Check& k : c.checks)
        out += ", check " + std::to_string(k.object) + " " + widths[static_cast<int>(k.width)] + " at " + Hex(k.offset);
    if (c.mask) {
        char bits[24];
        std::snprintf(bits, sizeof bits, "0x%llX", static_cast<unsigned long long>(c.mask));
        out += std::string(", bits ") + bits;
    }
    return out;
}

void DiscoverValues(const Image& img, const Analysis& an, std::map<std::string, values::Chain>& out, std::map<std::string, std::string>& missing) {
    std::string why;
    Fail fail(why);
    const auto miss = [&](std::initializer_list<const char*> names) {
        for (const char* name : names) missing[name] = why;
    };

    std::uint32_t paused = 0;
    if (FindPauseFlag(img, an, paused, fail)) {
        values::Chain pause;
        pause.root = paused;
        pause.width = values::kDiscovered.at("paused");
        out["paused"] = pause;
    } else {
        miss({"paused"});
    }

    SavedPlayer saved;
    if (FindSavedPlayer(img, an, saved, fail)) {
        values::Chain player;
        player.root = saved.root;
        player.hops = {saved.player, 0};
        player.casts = {{2, 0, saved.cast}};
        player.width = values::kDiscovered.at("player");
        out["player"] = player;
        values::Chain health = player;
        health.hops.back() = saved.health;
        health.width = values::kDiscovered.at("health");
        out["health"] = health;
        AimBit aim;
        if (FindAimBit(img, an, aim, fail)) {
            values::Chain aiming = player;
            aiming.hops.back() = aim.word;
            aiming.width = values::kDiscovered.at("aiming");
            aiming.mask = std::uint64_t{1} << kAimShift;
            out["aiming"] = aiming;
        } else {
            miss({"aiming"});
        }
        LevelName name;
        if (FindLevelName(img, an, saved.root, name, fail)) {
            values::Chain level;
            level.root = saved.root;
            level.hops = {name.field, name.crc};
            level.width = values::kDiscovered.at("level");
            out["level"] = level;
        } else {
            miss({"level"});
        }
    } else {
        miss({"player", "health", "aiming", "level"});
    }

    PlayerWalk w;
    SlotTable slots;
    if (!WalkTorchAccessor(img, an, w, fail) || !FindSlotTable(img, an, slots, fail)) {
        miss({"equipment", "torch", "aim_hand_1", "aim_hand_2", "aim_hand_3"});
        return;
    }
    values::Chain player;
    player.root = w.root;
    player.hops = {w.holderList, w.holder, 0, w.inventory};
    player.casts = {{4, w.playerAt, w.playerCast}};
    const values::Check guard{5, static_cast<std::uint32_t>(slots.guard), values::Width::U16};
    const auto inTable = [&](std::uint8_t s) {
        if ((s + 1) * 8 <= slots.size) return true;
        fail("slot %u is past the slot table's %lld bytes", s, static_cast<long long>(slots.size));
        return false;
    };

    if (inTable(w.torchSlot)) {
        values::Chain equipment = player;
        equipment.hops.push_back(slots.table + 8 * w.torchSlot);
        equipment.width = values::kDiscovered.at("equipment");
        equipment.checks = {guard};
        out["equipment"] = equipment;

        values::Chain torch = equipment;
        torch.hops.push_back(w.torchHolder);
        torch.hops.push_back(0);
        torch.casts.push_back({6, 0, w.componentCast});
        torch.width = values::kDiscovered.at("torch");
        out["torch"] = torch;
    } else {
        miss({"equipment", "torch"});
    }

    AimState aim;
    std::vector<std::uint64_t> aiming;
    std::vector<std::uint8_t> hands;
    const auto handsFit = [&] {
        if (hands.size() != 3) return fail("the hands are %zu slots, not the three the profile reads", hands.size());
        return inTable(hands[0]) && inTable(hands[1]) && inTable(hands[2]);
    };
    if (!FindAimState(img, an, w, aim, fail) || !DiscoverAimingStates(img, an, aim.mask, aiming, fail) ||
        !FindHandSlots(img, an, aim.fetch, hands, fail) || !handsFit()) {
        miss({"aim_hand_1", "aim_hand_2", "aim_hand_3"});
        return;
    }
    for (std::size_t h = 0; h < hands.size(); ++h) {
        const std::uint8_t s = hands[h];
        const std::string name = "aim_hand_" + std::to_string(h + 1);
        values::Chain c = player;
        c.hops.push_back(slots.table + 8 * s);
        c.hops.push_back(aim.offset);
        c.casts.push_back({6, 0, aim.weaponCast});
        c.width = values::kDiscovered.at(name);
        c.truthy = aiming;
        c.checks = {guard};
        out[name] = c;
    }
}

}  // namespace uht::four_a
