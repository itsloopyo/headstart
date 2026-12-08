// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// What the gates and the crosshair read of the game: the menu page, the
// player slots, the ship getter, the application states and the state
// machine's slot.

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>
#include <tuple>

#include "discovery_match.h"
#include "discovery_parts.h"

namespace uht::nms::discover {
namespace {

constexpr int kR10 = 10;
// The most the player slot array has been seen to span, and well past it.
constexpr std::uint32_t kMaxPlayerSlotBytes = 0x800;

// What `read` finds in the class's vtable, one answer for each distinct
// function that has the shape: a section condition tests itself in one of its
// slots, found by the shape of that slot's code, not by its place.
template <class T, class Read>
std::vector<T> InEachSlot(const Image& img, std::uint32_t vt, Read read) {
    std::set<std::uint32_t> seen;
    std::vector<T> out;
    for (int s = 0, n = SlotCount(img, vt); s < n; ++s) {
        const std::uint32_t fn = Slot(img, vt, s);
        if (!seen.insert(fn).second) continue;
        if (const std::optional<T> v = read(fn)) out.push_back(*v);
    }
    return out;
}

// The game's own "is a menu up": mov rcx,[rip+globals]; add rcx,base;
// mov eax,[rcx+field] (build_resolver.cpp ResolveMenuPage).
std::optional<std::uint32_t> MenuPageIn(const Image& img, std::uint32_t fn, std::uint32_t globals) {
    const std::vector<Insn> in = Decode(img, fn, 24);
    for (std::size_t i = 0; i + 2 < in.size(); ++i) {
        std::uint32_t g = 0, base = 0;
        if (!RipLoad(in[i], kRcx, g) || g != globals || !AddImm(in[i + 1], kRcx, base)) continue;
        const Insn& m = in[i + 2];
        if (m.opcode == 0x8B && !m.rex_w && m.reg == kRax && m.IsMem(kRcx)) return base + static_cast<std::uint32_t>(m.disp);
    }
    return std::nullopt;
}

//     mov rax,[rip+globals] ... lea r10,[rax+end]; lea rcx,[rax+begin]
//     loop: mov rax,[rcx]; ... cmp byte [rax+connected], n; setae
std::optional<Players> PlayersIn(const Image& img, std::uint32_t fn, std::uint32_t globalsRva) {
    bool globals = false;
    std::optional<std::uint32_t> begin, end, connected;
    std::uint8_t atLeast = 0;
    // The loop sits past an early return, so this follows the code on.
    for (const Insn& in : Decode(img, fn, 48)) {
        std::uint32_t g = 0;
        if (RipLoad(in, kRax, g) && g == globalsRva) globals = true;
        if (in.opcode == 0x8D && in.rex_w && in.IsMem(kRax) && in.disp > 0) {
            if (in.reg == kR10) end = static_cast<std::uint32_t>(in.disp);
            else if (in.reg == kRcx) begin = static_cast<std::uint32_t>(in.disp);
        }
        if (begin && IsCmpByteMem(in, kRax) && in.disp > 0 && in.imm > 0) {
            connected = static_cast<std::uint32_t>(in.disp);
            atLeast = static_cast<std::uint8_t>(in.imm);
            break;
        }
    }
    if (!globals || !begin || !end || !connected || *end <= *begin || (*end - *begin) % 8 || *end - *begin > kMaxPlayerSlotBytes)
        return std::nullopt;
    return Players{*begin, *end, *connected, atLeast};
}

// mov rcx,[rip+globals]; add rcx,player; call ship. Exactly one ask: a second
// would leave which one is the ship's a guess, and the getter is called from
// the crosshair's draw.
std::optional<Ship> ShipIn(const Image& img, std::uint32_t fn, std::uint32_t globals) {
    // It reads the engine's state first; the ask is a hundred-odd bytes in.
    const std::vector<Insn> in = Decode(img, fn, 96);
    std::vector<Ship> asks;
    for (std::size_t i = 0; i + 2 < in.size(); ++i) {
        std::uint32_t g = 0, player = 0;
        if (!RipLoad(in[i], kRcx, g) || g != globals || !AddImm(in[i + 1], kRcx, player) || !insn::IsCall(in[i + 2])) continue;
        asks.push_back(Ship{player, in[i + 2].target});
    }
    if (asks.size() != 1) return std::nullopt;
    return asks.front();
}

// The character states with no walking horizon, by the values the game's own
// enum table gives their names (no-mans-sky-headtracking's notes "automatic
// gravity-relative yaw": 14 Death, 15 FullBodyOverride, 16 Spacewalk,
// 17 SpacewalkAtmosphere). Each entry is the value, then a pointer to its name,
// 16 bytes apart in the names' order. Nothing unless exactly one table names
// all four.
struct NoHorizon {
    std::int32_t death, fullBody, spacewalk, spacewalkAtmosphere;
};
constexpr std::uint32_t kEnumEntry = 16;

bool PointsAtName(const Image& img, std::uint32_t at, const char* name) {
    const std::optional<std::uint32_t> rva = img.RvaOf(img.Pointer(at));
    const std::size_t n = std::strlen(name) + 1;
    return rva && img.Has(*rva, n) && std::memcmp(img.At(*rva), name, n) == 0;
}

std::optional<NoHorizon> NoHorizonStates(const Image& img, std::string& why) {
    const char* kNames[] = {"Death", "FullBodyOverride", "Spacewalk", "SpacewalkAtmosphere"};
    std::vector<NoHorizon> found;
    for (const std::uint32_t name : Strings(img, kNames[3])) {
        const std::uint64_t pointer = img.PointerOf(name);
        for (const char* section : {".rdata", ".data"}) {
            const Section* s = img.SectionNamed(section);
            if (!s) continue;
            for (const std::uint32_t last : img.Find(*s, &pointer, sizeof(pointer), 8)) {
                if (last < s->rva + 3 * kEnumEntry + 8) continue;
                bool named = true;
                for (std::uint32_t i = 0; i < 3; ++i) named = named && PointsAtName(img, last - (3 - i) * kEnumEntry, kNames[i]);
                if (!named) continue;
                const auto value = [&](std::uint32_t i) { return img.I32(last - (3 - i) * kEnumEntry - 8); };
                found.push_back({value(0), value(1), value(2), value(3)});
            }
        }
    }
    if (found.size() != 1) {
        why = Format("%zu tables name the character states Death, FullBodyOverride, Spacewalk and SpacewalkAtmosphere in a row", found.size());
        return std::nullopt;
    }
    return found[0];
}

bool IsJe(const Insn& in) { return in.relative && ((in.map == 0 && in.opcode == 0x74) || (in.map == 1 && in.opcode2 == 0x84)); }

// cmp r32, imm8 (83 /7), on register `reg` when it is not -1.
bool IsCmpRegImm(const Insn& in, int reg, std::int32_t imm) {
    return in.map == 0 && in.opcode == 0x83 && in.has_modrm && in.mod == 3 && in.reg == 7 && !in.rex_w && (reg < 0 || in.rm == reg) &&
           in.has_imm && in.imm == imm;
}

// mov reg, [base + disp] with no index, 64-bit when `wide`.
bool IsFieldLoad(const Insn& in, bool wide) {
    return in.map == 0 && in.opcode == 0x8B && in.rex_w == wide && !in.opsize16 && in.HasMemory() && in.index == Insn::kNone && in.base != Insn::kRip &&
           in.base != insn::kRsp && in.disp > 0;
}

// Where the character's state is kept, from the one place the game reads it
// down the player and skips its work for both a full-body animation and death:
//     mov rA, [player + holder]; mov rB, [rA + character]; mov eax, [rB + state]
//     cmp eax, FullBodyOverride; je T; cmp eax, Death; je T
// (the two compares in either order). Each Steam build from 2026-09-17 to
// 2026-12-03 and the Game Pass 2026-09-21 build has the one such place, with
// +0x148, +0x10, +0x214; the 2026-06 Steam build has it with +0x224.
struct StateField {
    std::uint32_t holder, character, state;
    bool operator<(const StateField& o) const { return std::tie(holder, character, state) < std::tie(o.holder, o.character, o.state); }
};
std::set<StateField> StateFields(const Image& img, const std::vector<Chunk>& chunks, const NoHorizon& n) {
    std::set<StateField> out;
    if (n.fullBody < 0 || n.fullBody > 0x7F || n.death < 0 || n.death > 0x7F) return out;
    const Section& text = img.Text();
    const std::uint8_t* code = img.At(text.rva);
    for (std::uint32_t i = 0; i + 3 <= text.size; ++i) {
        // cmp r32, imm8 against either state.
        if (code[i] != 0x83 || (code[i + 1] & 0xF8) != 0xF8 || (code[i + 2] != n.fullBody && code[i + 2] != n.death)) continue;
        const std::int32_t first = code[i + 2];
        const std::int32_t second = first == n.fullBody ? n.death : n.fullBody;
        std::uint32_t at = text.rva + i;
        // A REX.B before it names r8d to r15d.
        if (at > text.rva && (img.U8(at - 1) & 0xF0) == 0x40) --at;
        const std::vector<Insn> four = Decode(img, at, 4);
        if (four.size() < 4 || !IsCmpRegImm(four[0], -1, first) || !IsJe(four[1]) || !IsCmpRegImm(four[2], four[0].rm, second) || !IsJe(four[3]) ||
            four[1].target != four[3].target)
            continue;
        const Around around = CodeAround(img, chunks, at);
        const auto cmp = std::find_if(around.code.begin(), around.code.end(), [&](const Insn& in) { return in.rva == at; });
        if (cmp == around.code.end() || cmp - around.code.begin() < 3) continue;
        const Insn& state = *(cmp - 1);
        const Insn& character = *(cmp - 2);
        const Insn& holder = *(cmp - 3);
        const bool adjacent = holder.rva + holder.len == character.rva && character.rva + character.len == state.rva && state.rva + state.len == at;
        if (!adjacent || !IsFieldLoad(state, false) || state.reg != four[0].rm || !IsFieldLoad(character, true) || character.reg != state.base ||
            !IsFieldLoad(holder, true) || holder.reg != character.base)
            continue;
        out.insert({static_cast<std::uint32_t>(holder.disp), static_cast<std::uint32_t>(character.disp), static_cast<std::uint32_t>(state.disp)});
    }
    return out;
}

// movups/movaps xmm, [base + disp] and movups/movaps [base + disp], xmm.
bool IsVectorMove(const Insn& in, bool store) {
    const bool op = store ? in.opcode2 == 0x11 || in.opcode2 == 0x29 : in.opcode2 == 0x10 || in.opcode2 == 0x28;
    return in.map == 1 && !in.vex && in.rep == 0 && !in.opsize16 && op && in.HasMemory() && in.index == Insn::kNone && in.base != Insn::kRip &&
           in.base != insn::kRsp && in.disp > 0;
}

// The body's up, from where the game works out the up the explorer walks on
// (the field the torch update lays the beam out against, Torch::upField): it
// loads the body's transform from the player, right, up, back and position
// rows 16 bytes apart, asks for gravity at the position and stores the answer
// in that field. The up is the transform's second row. The Steam builds from
// 2026-09-17 to 2026-11-04 give +0x320, the field no-mans-sky-headtracking read.
constexpr int kTransformWithin = 24;
std::set<std::uint32_t> BodyUps(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t upField) {
    std::set<std::uint32_t> out;
    const Section& text = img.Text();
    const std::uint8_t* code = img.At(text.rva);
    for (std::uint32_t i = 0; i + 7 <= text.size; ++i) {
        // movups/movaps [base + disp32], xmm with no SIB: the field follows the ModRM byte.
        if (code[i] != 0x0F || (code[i + 1] != 0x11 && code[i + 1] != 0x29) || (code[i + 2] >> 6) != 2 || (code[i + 2] & 7) == 4) continue;
        std::uint32_t field;
        std::memcpy(&field, code + i + 3, sizeof(field));
        if (field != upField) continue;
        std::uint32_t at = text.rva + i;
        if (at > text.rva && (img.U8(at - 1) & 0xF0) == 0x40) --at;
        const std::vector<Insn> one = Decode(img, at, 1);
        if (one.empty() || !IsVectorMove(one[0], true) || one[0].disp != upField) continue;
        const Around around = CodeAround(img, chunks, at);
        const auto store = std::find_if(around.code.begin(), around.code.end(), [&](const Insn& in) { return in.rva == at; });
        if (store == around.code.end()) continue;
        std::set<std::int64_t> rows;
        for (auto in = store; in != around.code.begin() && store - in < kTransformWithin;) {
            --in;
            if (IsVectorMove(*in, false) && in->base == one[0].base) rows.insert(in->disp);
        }
        for (const std::int64_t r : rows)
            if (rows.count(r + 0x10) && rows.count(r + 0x20) && rows.count(r + 0x30)) {
                out.insert(static_cast<std::uint32_t>(r + 0x10));
                break;
            }
    }
    return out;
}

}  // namespace

void FindWalking(const Image& img, const std::vector<Chunk>& chunks, Resolved& r) {
    if (!r.ship) {
        r.notes.push_back("discovery: no walking up: no player was found (the ship getter names it)");
        return;
    }
    if (!r.torch) {
        r.notes.push_back("discovery: no walking up: the torch update, which names the up the explorer walks on, was not found");
        return;
    }
    std::string why;
    const std::optional<NoHorizon> states = NoHorizonStates(img, why);
    if (!states) {
        r.notes.push_back("discovery: no walking up: " + why);
        return;
    }
    const std::set<StateField> fields = StateFields(img, chunks, *states);
    if (fields.size() != 1) {
        r.notes.push_back(Format("discovery: no walking up: %zu places read the character's state down the player and skip a full-body animation and death",
                                 fields.size()));
        return;
    }
    const std::set<std::uint32_t> ups = BodyUps(img, chunks, r.torch->upField);
    if (ups.size() != 1) {
        r.notes.push_back(Format("discovery: no walking up: %zu body transforms are read where the game stores the up at player +0x%X", ups.size(),
                                 r.torch->upField));
        return;
    }
    const StateField& f = *fields.begin();
    r.walking = Walking{f.holder, f.character, f.state, *ups.begin(), {states->death, states->fullBody, states->spacewalk, states->spacewalkAtmosphere}};
}

void FindMenuPage(const Image& img, Resolved& r) {
    std::uint32_t vt = 0;
    std::string why;
    if (!Vtable(img, "cGcGenericSectionConditionInventoryOpen", vt, why)) {
        r.notes.push_back("discovery: no menu page: " + why);
        return;
    }
    const std::vector<std::uint32_t> pages = InEachSlot<std::uint32_t>(img, vt, [&](std::uint32_t fn) { return MenuPageIn(img, fn, r.globals); });
    if (pages.size() != 1) {
        r.notes.push_back(Format("discovery: no menu page: the inventory condition reads %zu pages from the globals block, not one", pages.size()));
        return;
    }
    r.menuPage = pages[0];
}

// The engine's own "another explorer is here", cGcGenericSectionConditionInMultiplayer.
void FindPlayers(const Image& img, Resolved& r) {
    std::uint32_t vt = 0;
    std::string why;
    if (!Vtable(img, "cGcGenericSectionConditionInMultiplayer", vt, why)) {
        r.notes.push_back("discovery: no player slots: " + why);
        return;
    }
    const std::vector<Players> found = InEachSlot<Players>(img, vt, [&](std::uint32_t fn) { return PlayersIn(img, fn, r.globals); });
    if (found.size() != 1) {
        r.notes.push_back(Format("discovery: no player slots: the multiplayer condition walks %zu slot arrays in the globals block, not one", found.size()));
        return;
    }
    r.players = found[0];
}

// The player and the ship it is in, from cGcGenericSectionConditionShipEngineStatus,
// which asks first. That is the getter the mod's aim target calls
// (no-mans-sky-headtracking build_profile.cpp playerShipRva, 0x01482400 on
// 20260930); the vehicle weapon condition's twin of it asks for another component.
void FindShip(const Image& img, Resolved& r) {
    std::uint32_t vt = 0;
    std::string why;
    if (!Vtable(img, "cGcGenericSectionConditionShipEngineStatus", vt, why)) {
        r.notes.push_back("discovery: no ship getter: " + why);
        return;
    }
    const std::vector<Ship> found = InEachSlot<Ship>(img, vt, [&](std::uint32_t fn) { return ShipIn(img, fn, r.globals); });
    if (found.size() != 1) {
        r.notes.push_back(Format("discovery: no ship getter: the ship engine condition asks for the player's ship %zu ways, not one", found.size()));
        return;
    }
    r.ship = found[0];
}

// Every application state's vtable, the play state first. Without the play
// state none are kept, since in_play could not tell play from the rest.
void FindStates(const Image& img, Resolved& r) {
    const char* kStates[] = {kPlayState,
                             "cGcApplicationTitleScreenState",
                             "cGcApplicationGameModeSelectorState",
                             "cGcApplicationBootState",
                             "cGcApplicationGlobalLoadState",
                             "cGcApplicationLocalLoadState",
                             "cGcApplicationBaseLoadingState",
                             "cGcApplicationDeathState",
                             "cGcApplicationGalacticMapState",
                             "cGcApplicationAmbientGameState",
                             "cGcApplicationScratchpadState",
                             "cGcApplicationShutdownState",
                             "cGcApplicationCoreServicesState",
                             "cGcApplicationSmokeTestState"};
    for (const char* s : kStates) {
        std::uint32_t vt = 0;
        std::string why;
        if (Vtable(img, s, vt, why)) r.states.emplace_back(s, vt);
        else if (std::strcmp(s, kPlayState) == 0) {
            r.notes.push_back("discovery: no " + std::string(s) + ", so in_play never reads: " + why);
            r.states.clear();
            return;
        }
    }
}

// The state machine's current state: where the game reads it to name it, it
// loads the slot, tests it for null and takes "FSM_NOSTATE" when it is null
// (StateSlotRead). Every such read, leaf functions' too, must name the one slot.
void FindStateSlot(const Image& img, const std::vector<Chunk>& chunks, Resolved& r) {
    std::set<std::uint32_t> slots;
    std::size_t reads = 0, leafReads = 0;
    const Refs refs = RefsTo(img, chunks, Strings(img, "FSM_NOSTATE"));
    if (refs.unread) {
        r.notes.push_back(Format("discovery: no state slot: %zu references to \"FSM_NOSTATE\" sit in code the decoder cannot read", refs.unread));
        return;
    }
    for (const auto& [target, named] : refs.by)
        for (const Insn& ref : named) {
            const Around around = CodeAround(img, chunks, ref.rva);
            const auto at = std::find_if(around.code.begin(), around.code.end(), [&](const Insn& in) { return in.rva == ref.rva; });
            if (at == around.code.end()) continue;
            const std::optional<std::uint32_t> slot = StateSlotRead(around.code, static_cast<std::size_t>(at - around.code.begin()), img.Data());
            if (!slot) continue;
            slots.insert(*slot);
            ++(PrimaryAt(chunks, ref.rva) ? reads : leafReads);
        }
    if (slots.size() != 1) {
        r.notes.push_back(Format("discovery: no state slot: the reads that fall back to \"FSM_NOSTATE\" test %zu globals, not one", slots.size()));
        return;
    }
    r.stateSlot = *slots.begin();
    r.notes.push_back(Format("discovery: the state slot RVA 0x%X is read before the \"FSM_NOSTATE\" fallback %zu time(s) in functions, %zu in leaf code",
                             *r.stateSlot, reads, leafReads));
}

}  // namespace uht::nms::discover
