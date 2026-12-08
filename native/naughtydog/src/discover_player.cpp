// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <array>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "code_match.h"
#include "discover_steps.h"

namespace uht::nd::found {
namespace {

// The engine registers each script function by its name's hash, `lea rax, [definition]; movabs r8, hash`.
std::uint32_t ScriptDefinition(const Image& image, const char* name) {
    const std::uint64_t hash = NameHash(name);
    std::set<std::uint32_t> definitions;
    for (const std::uint32_t at : image.FindData(&hash, sizeof(hash))) {
        if (at < 9 || image.Base()[at - 2] != 0x49 || image.Base()[at - 1] != 0xB8) continue;
        const auto lea = image.Decode(at - 9);
        if (lea && lea->len == 7 && IsLea(*lea, kRax) && lea->IsRipRelative()) definitions.insert(lea->RipTarget());
    }
    if (definitions.size() != 1)
        throw std::runtime_error(std::to_string(definitions.size()) + " registrations of the script function " + name + "; one was expected");
    return *definitions.begin();
}

// A script function whose definition the engine fills as it starts: elsewhere it binds the function to the
// definition, `lea rdx, [function]; lea rcx, [definition]`.
std::uint32_t ScriptFunction(const Image& image, const char* name) {
    const std::uint32_t definition = ScriptDefinition(image, name);
    std::set<std::uint32_t> functions;
    for (const std::uint32_t r : image.RipRefs(definition)) {
        // RipRefs may name an instruction from a byte past its REX prefix.
        for (const std::uint32_t start : {r, r - 1}) {
            const auto bind = image.Decode(start);
            if (!bind || bind->len != 7 || !IsLea(*bind, kRcx) || !bind->IsRipRelative() || bind->RipTarget() != definition) continue;
            const auto fn = image.Decode(start - 7);
            if (fn && fn->len == 7 && IsLea(*fn, kRdx) && fn->IsRipRelative()) functions.insert(fn->RipTarget());
        }
    }
    if (functions.size() != 1)
        throw std::runtime_error(std::to_string(functions.size()) + " functions bound to the script function " + name + "; one was expected");
    return *functions.begin();
}

// The RVA the image's pointer at `at` names, when it names one inside the image.
std::optional<std::uint32_t> PointerAt(const Image& image, std::uint64_t at) {
    std::uint64_t pointer = 0;
    if (!image.Has(at, sizeof(pointer))) return std::nullopt;
    std::memcpy(&pointer, image.Base() + at, sizeof(pointer));
    const std::uint64_t rva = pointer - image.PointersAt();
    if (pointer < image.PointersAt() || !image.Has(rva, 1) || rva > 0xFFFFFFFFull) return std::nullopt;
    return static_cast<std::uint32_t>(rva);
}

// The displacement a callable's call slot jumps through, when `fn` is that slot: `mov rax, rcx; mov rcx, [rdx];
// jmp [rax + d]`, the callable handing its one argument on to the function it keeps at + d.
std::optional<std::int64_t> CallThrough(const Image& image, std::uint32_t fn) {
    const std::vector<Insn> code = image.DecodeRange(fn, fn + 12);
    if (code.size() < 3) return std::nullopt;
    const bool keepsThis = CopiedFrom(code[0], kRax) == kRcx;
    const bool takesArgument = IsLoadQword(code[1], kRcx, kRdx, 0);
    const Insn& jmp = code[2];
    if (!keepsThis || !takesArgument || !(jmp.opcode == 0xFF && jmp.has_modrm && (jmp.reg & 7) == 4 && jmp.IsMem(kRax) && jmp.disp > 0))
        return std::nullopt;
    return jmp.disp;
}

// A script function whose definition is laid out in the image: a word of the definition is a callable's table
// (+8 in player-force-facing/f's at 35c5fb0, tlou-ii.exe 1.6.10721.0105), whose call slot (c88780) jumps through the
// function the callable keeps at + 8, so the function is at + 0x10 (c90340 there).
std::uint32_t LaidOutScriptFunction(const Image& image, const char* name) {
    const std::uint32_t definition = ScriptDefinition(image, name);
    constexpr std::uint32_t kDefinitionWords = 6, kTableSlots = 8;
    std::set<std::uint64_t> places;
    for (std::uint32_t word = 0; word < kDefinitionWords; ++word) {
        const auto table = PointerAt(image, definition + word * 8ull);
        if (!table) continue;
        for (std::uint32_t slot = 0; slot < kTableSlots; ++slot) {
            const auto fn = PointerAt(image, *table + slot * 8ull);
            if (!fn) break;
            if (const auto through = CallThrough(image, *fn)) places.insert(definition + word * 8ull + *through);
        }
    }
    if (places.size() != 1)
        throw std::runtime_error(std::string("the definition of the script function ") + name + " (+" + Hex(definition) + ") has " +
                                 std::to_string(places.size()) + " callables whose call slot jumps through a function they keep; one was expected");
    const auto rva = PointerAt(image, *places.begin());
    if (!rva || !image.Decode(*rva))
        throw std::runtime_error(std::string("the definition of the script function ") + name + " (+" + Hex(definition) +
                                 ") holds no function in the image's code at +" + Hex(*places.begin() - definition));
    return *rva;
}

constexpr char kLookAtScript[] = "player-ik-look-at";
constexpr char kForceFacingScript[] = "player-force-facing/f";

// The first `mov rcx, [rax + C]` within a few instructions past `from`, with nothing between changing rax.
std::optional<std::size_t> LoadFromRax(const std::vector<Insn>& code, std::size_t from) {
    for (std::size_t j = from; j < code.size() && j < from + 12; ++j) {
        const Insn& i = code[j];
        if (i.opcode == 0x8B && i.rex_w && i.reg == kRcx && i.IsMem(kRax) && i.disp > 0) return j;
        if (IsCall(i) || MayWrite(i, kRax)) return std::nullopt;
    }
    return std::nullopt;
}

// Whether r9's last write in code[from, to) is lea r9, [rsp + d].
bool TargetOnStack(const std::vector<Insn>& code, std::size_t from, std::size_t to) {
    for (std::size_t m = to; m-- > from;) {
        if (IsLea(code[m], kR9) && code[m].IsMem(kRsp)) return true;
        if (MayWrite(code[m], kR9)) return false;
    }
    return false;
}

enum class Vec { Load, Store };

// A vector store or load whose memory operand is [base + index + disp], disp as given.
bool IsIndexedVec(const Insn& i, Vec access, std::int64_t disp) {
    return (access == Vec::Store ? IsVecStore(i, i.reg) : IsVecLoad(i, i.reg)) && i.base != Insn::kRip && i.base != Insn::kNone && i.index != Insn::kNone &&
           i.disp == disp;
}

}  // namespace

// player-ik-look-at gets the player (call; test rax, rax; je) and soon loads a field of it (mov rcx, [rax + C]).
void FindPlayer(const Image& image, Found& f) {
    const std::uint32_t script = ScriptFunction(image, kLookAtScript);
    const auto part = image.PartOf(script);
    if (!part) throw std::runtime_error(std::string(kLookAtScript) + " (+" + Hex(script) + ") has no entry in the exception directory");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    std::set<std::uint32_t> getters;
    for (std::size_t k = 0; k + 3 < code.size(); ++k)
        if (IsCall(code[k]) && IsTestSelf(code[k + 1], kRax) && IsJe(code[k + 2]) && LoadFromRax(code, k + 3)) getters.insert(code[k].target);
    if (getters.size() != 1)
        throw std::runtime_error(std::string(kLookAtScript) + " (+" + Hex(script) + ") gets " + std::to_string(getters.size()) +
                                 " things it reaches into; one, the player, was expected");
    f.player = *getters.begin();
}

// player-ik-look-at, past the player's getter, loads the player's look-at controller (mov rcx, [rax + C]) and the
// controller's table (mov rax, [rcx]), and calls the request (call [rax + R]) with its priority in edx and its target
// on the stack in r9.
void FindLookAt(const Image& image, Found& f) {
    const std::uint32_t script = ScriptFunction(image, kLookAtScript);
    const auto part = image.PartOf(script);
    if (!part) throw std::runtime_error(std::string(kLookAtScript) + " (+" + Hex(script) + ") has no entry in the exception directory");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (std::size_t k = 0; k + 3 < code.size(); ++k) {
        if (!IsCall(code[k]) || code[k].target != f.player || !IsTestSelf(code[k + 1], kRax) || !IsJe(code[k + 2])) continue;
        const auto at = LoadFromRax(code, k + 3);
        if (!at || *at + 1 >= code.size() || !IsLoadQword(code[*at + 1], kRax, kRcx, 0)) continue;
        for (std::size_t j = *at + 2; j < code.size() && j < *at + 40; ++j) {
            const Insn& i = code[j];
            if (IsCall(i) || MayWrite(i, kRax) || MayWrite(i, kRcx)) break;
            if (i.opcode == 0xFF && i.has_modrm && i.reg == 2 && i.IsMem(kRax) && i.index == Insn::kNone && ImmediateIn(code, j, kRdx) &&
                TargetOnStack(code, k + 3, j)) {
                found.insert({static_cast<std::uint32_t>(code[*at].disp), static_cast<std::uint32_t>(i.disp)});
                break;
            }
        }
    }
    if (found.size() != 1)
        throw std::runtime_error(std::string(kLookAtScript) + " (+" + Hex(script) + ") calls " + std::to_string(found.size()) +
                                 " requests on a field of its player; one, the look-at controller's, was expected");
    f.lookAt.controller = found.begin()->first;
    f.lookAt.request = found.begin()->second;
}

namespace {

bool IsIndirectCall(const Insn& i) { return i.opcode == 0xFF && i.has_modrm && (i.reg & 7) == 2 && !i.vex && i.map == 0; }

// The last instruction in code[from, k) that may write the general register `reg`, stepping over calls when `reg`
// is one a call keeps; nothing when a call may change it first.
std::optional<std::size_t> LastWriteOf(const std::vector<Insn>& code, std::size_t from, std::size_t k, int reg) {
    while (k-- > from) {
        if (IsCall(code[k]) || IsIndirectCall(code[k])) {
            if (IsNonVolatile(reg)) continue;
            return std::nullopt;
        }
        if (MayWrite(code[k], reg)) return k;
    }
    return std::nullopt;
}

// The last instruction before `k` that names xmm`x` as what it writes (ModRM.reg of a 0F-map instruction that is not
// a store), with no call between.
std::optional<std::size_t> LastXmmWriteOf(const std::vector<Insn>& code, std::size_t k, int x) {
    while (k-- > 0) {
        const Insn& i = code[k];
        if (IsCall(i) || IsIndirectCall(i)) return std::nullopt;
        if (i.map != 1 || !i.has_modrm || i.reg != x) continue;
        const std::uint8_t op = i.opcode2;
        const bool store = i.mod != 3 && (op == 0x11 || op == 0x13 || op == 0x17 || op == 0x29 || op == 0x2B || op == 0x7F || op == 0xD6 || op == 0xE7);
        if (!store) return k;
    }
    return std::nullopt;
}

// The last store to [rsp + disp] before `k`, with no call between.
std::optional<std::size_t> LastStackStoreOf(const std::vector<Insn>& code, std::size_t k, std::int64_t disp) {
    while (k-- > 0) {
        const Insn& i = code[k];
        if (IsCall(i) || IsIndirectCall(i)) return std::nullopt;
        const bool stores = i.opcode == 0x88 || i.opcode == 0x89 || i.opcode == 0xC6 || i.opcode == 0xC7 ||
                            (i.map == 1 && (i.opcode2 == 0x11 || i.opcode2 == 0x29 || i.opcode2 == 0x7F));
        if (stores && i.IsMem(kRsp) && i.disp == disp) return k;
    }
    return std::nullopt;
}

bool IsMovImmediateTo(const Insn& i, int reg) {
    return !i.has_modrm && !i.vex && i.map == 0 && (i.opcode & 0xF8) == 0xB8 && ((i.opcode & 7) | (i.rex_b ? 8 : 0)) == reg && i.has_imm;
}

using GlanceArgs = std::tuple<std::uint32_t, std::uint32_t, std::uint8_t, std::uint32_t>;

// The arguments of a request made at code[c] through the table of the function's own object (`this`, kept from rcx
// in a register before the table is read), when every one of them is a constant: the priority in edx, the chain in
// r8d (outright, or as edx plus a constant), the target on the stack in r9, the rate a float constant stored at
// [rsp + 0x28] and the mode a byte stored at [rsp + 0x30], the request's sixth and seventh arguments.
std::optional<GlanceArgs> SelfAsk(const Image& image, const std::vector<Insn>& code, std::size_t c, std::uint32_t request) {
    const Insn& call = code[c];
    std::size_t load = c;
    if (call.mod == 3) {
        const auto w = LastWriteOf(code, 0, c, call.rm);
        if (!w) return std::nullopt;
        load = *w;
    }
    const Insn& slot = code[load];
    if (!(slot.opcode == 0xFF || slot.opcode == 0x8B) || !slot.HasMemory() || slot.index != Insn::kNone || slot.base == Insn::kRip ||
        slot.disp != static_cast<std::int64_t>(request) || (slot.opcode == 0x8B && (!slot.rex_w || load == c)))
        return std::nullopt;
    const int table = slot.base;
    const auto readTable = LastWriteOf(code, 0, load, table);
    if (!readTable || !IsLoadQword(code[*readTable], table, code[*readTable].base, 0) || code[*readTable].base == Insn::kRip) return std::nullopt;
    const int self = code[*readTable].base;
    const auto handsSelf = LastWriteOf(code, 0, c, kRcx);
    if (!handsSelf || CopiedFrom(code[*handsSelf], kRcx) != self) return std::nullopt;
    // Walked forward from the function's start, since a walk back runs into the pops of epilogues the code jumps over.
    std::size_t kept = 0;
    while (kept < *readTable && !MayWrite(code[kept], self)) ++kept;
    if (kept == *readTable || CopiedFrom(code[kept], self) != kRcx || !IsNonVolatile(self) || LastWriteOf(code, 0, kept, kRcx)) return std::nullopt;

    const auto priority = LastWriteOf(code, 0, c, kRdx);
    if (!priority || !IsMovImmediateTo(code[*priority], kRdx)) return std::nullopt;
    const std::uint32_t p = static_cast<std::uint32_t>(code[*priority].imm);
    const auto chainAt = LastWriteOf(code, 0, c, kR8);
    if (!chainAt) return std::nullopt;
    const Insn& chain = code[*chainAt];
    std::uint32_t ch = 0;
    if (IsMovImmediateTo(chain, kR8)) ch = static_cast<std::uint32_t>(chain.imm);
    else if (chain.opcode == 0x8D && !chain.rex_w && chain.reg == kR8 && chain.IsMem(kRdx) && *priority < *chainAt) ch = p + static_cast<std::uint32_t>(chain.disp);
    else return std::nullopt;
    if (!TargetOnStack(code, 0, c)) return std::nullopt;

    const auto modeAt = LastStackStoreOf(code, c, 0x30);
    if (!modeAt || code[*modeAt].opcode != 0xC6 || code[*modeAt].reg != 0 || !code[*modeAt].has_imm) return std::nullopt;
    const auto rateAt = LastStackStoreOf(code, c, 0x28);
    if (!rateAt) return std::nullopt;
    const Insn& store = code[*rateAt];
    if (!store.vex || store.map != 1 || store.opcode2 != 0x11 || store.rep != 0xF3) return std::nullopt;
    const auto loaded = LastXmmWriteOf(code, *rateAt, store.reg);
    if (!loaded) return std::nullopt;
    const Insn& load32 = code[*loaded];
    if (!load32.vex || load32.opcode2 != 0x10 || load32.rep != 0xF3 || !load32.IsRipRelative() || !image.Has(load32.RipTarget(), 4))
        return std::nullopt;
    std::uint32_t rate = 0;
    std::memcpy(&rate, image.Base() + load32.RipTarget(), sizeof(rate));
    return GlanceArgs{p, ch, static_cast<std::uint8_t>(code[*modeAt].imm), rate};
}

}  // namespace

// The look-at controller's own idle glance (bfbcc1 to bfbd6f, tlou-ii.exe 1.6.10721.0105) asks the controller itself
// for a look with constant arguments: it calls the request through its own virtual table on itself, with the mode
// stored as a byte at [rsp + 0x30] on the way. The backend asks as the glance does. Other askers, such as the one at
// d241ef that asks the player's controller with mode 1, ask through another object and are left out.
void FindGlance(const Image& image, Found& f) {
    const std::uint8_t modeStore[] = {0xC6, 0x44, 0x24, 0x30};
    std::set<GlanceArgs> asks;
    std::set<std::uint32_t> sites;
    for (const std::uint32_t at : image.FindData(modeStore, sizeof(modeStore))) {
        const std::vector<Insn> window = image.DecodeRange(at, at + 0xC0);
        if (window.empty() || window[0].opcode != 0xC6) continue;
        std::optional<std::uint32_t> callAt;
        for (const Insn& i : window) {
            if (IsCall(i)) break;
            if (!IsIndirectCall(i)) continue;
            if (i.mod == 3 || (i.IsMem(i.base) && i.base != Insn::kRip && i.disp == static_cast<std::int64_t>(f.lookAt.request))) callAt = i.rva;
            break;
        }
        if (!callAt || sites.count(*callAt)) continue;
        const auto fn = image.FunctionOf(at);
        const auto part = image.PartOf(at);
        if (!fn || !part || *fn > at) continue;
        const std::vector<Insn> code = image.DecodeRange(*fn, part->second);
        std::size_t c = 0;
        while (c < code.size() && code[c].rva < *callAt) ++c;
        if (c == code.size() || code[c].rva != *callAt) continue;
        sites.insert(*callAt);
        if (const auto ask = SelfAsk(image, code, c, f.lookAt.request)) asks.insert(*ask);
    }
    if (asks.size() != 1)
        throw std::runtime_error(std::to_string(asks.size()) + " sets of constant arguments a controller's own method asks its look-at request (+" +
                                 Hex(f.lookAt.request) + ") with; one, the idle glance's, was expected");
    const auto [priority, chain, mode, rate] = *asks.begin();
    Found::LookAt::Ask a;
    a.priority = priority;
    a.chain = chain;
    a.mode = mode;
    std::memcpy(&a.rate, &rate, sizeof(a.rate));
    if (!(a.rate > 0.0f && a.rate < 1000.0f))
        throw std::runtime_error("the idle glance asks its look-at with a blend rate of " + std::to_string(a.rate) + ", which is no rate");
    f.lookAt.glance = a;
}

// flashlight-override-dir walks the table of flashlights (add rcx, slot bytes; cmp edx, count) for the one the
// script names, then indexes it (imul r, r, slot bytes; lea rax, [table]) to write the direction it overrides with
// (vmovups [r + rax + override], xmm) and set the bit saying so (or byte [r + rax + flags], bit). The flashlights'
// update copies that override into the light's direction when the bit is set (test byte [.. + flags], bit;
// vmovups xmm, [.. + override]; vmovups [.. + direction], xmm). PrepareRenderFrameJob copies the whole table
// (mov r8d, slot bytes * count; lea rdx, [table]; call) into memory it keeps in the frame's parameters
// (mov [rax + field], copy).
void FindFlashlights(const Image& image, Found& f) {
    Found::Flashlights& l = f.flashlights;
    const std::uint32_t script = ScriptFunction(image, "flashlight-override-dir");
    const auto part = image.PartOf(script);
    if (!part) throw std::runtime_error("flashlight-override-dir (+" + Hex(script) + ") has no entry in the exception directory");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    const auto fail = [&](const char* what) {
        return std::runtime_error("flashlight-override-dir (+" + Hex(script) + ") does not " + what);
    };
    std::set<std::array<std::uint32_t, 5>> writes;
    for (std::size_t k = 1; k + 2 < code.size(); ++k) {
        if (!IsLea(code[k], kRax) || !code[k].IsRipRelative()) continue;
        const Insn& slot = code[k - 1];
        if (!(slot.opcode == 0x69 && slot.rex_w && slot.has_imm && slot.mod == 3)) continue;
        const Insn& store = code[k + 1];
        const Insn& set = code[k + 2];
        if (!IsIndexedVec(store, Vec::Store, store.disp) || store.disp <= 0) continue;
        if (!(set.opcode == 0x80 && set.reg == 1 && set.has_imm && set.HasMemory() && set.index != Insn::kNone)) continue;
        writes.insert({static_cast<std::uint32_t>(code[k].RipTarget()), static_cast<std::uint32_t>(slot.imm), static_cast<std::uint32_t>(store.disp),
                       static_cast<std::uint32_t>(set.disp), static_cast<std::uint32_t>(set.imm & 0xFF)});
    }
    if (writes.size() != 1) throw fail("write an override into one table of flashlights in one way");
    const auto [table, slotBytes, overrideAt, flags, bit] = *writes.begin();
    l.table = table;
    l.slotBytes = slotBytes;
    l.flags = flags;

    // The walk for the light the script names reads each slot's flashlight off its handle, taking the handle's
    // address in the table and checking the generation of what it points to, and reads the flashlight's owner the
    // same way, to compare with the character it was handed. The handle, owner and generation offsets come off those
    // reads.
    std::set<std::uint32_t> handles;
    for (std::size_t k = 0; k < code.size(); ++k) {
        const Insn& lea = code[k];
        if (!IsLea(lea, kRcx) || !lea.IsRipRelative() || lea.RipTarget() <= l.table || lea.RipTarget() >= l.table + l.slotBytes) continue;
        std::uint32_t generation = 0;
        bool owner = false;
        for (std::size_t j = k + 1; j < code.size() && j <= k + 40; ++j) {
            const Insn& i = code[j];
            const bool checks = i.opcode == 0x39 && !i.rex_w && i.IsMem(kRax) && i.index == Insn::kNone && i.disp > 0;
            if (checks && !generation) {
                generation = static_cast<std::uint32_t>(i.disp);
            } else if (generation && !owner && i.opcode == 0x8B && i.rex_w && i.IsMem(kRax) && i.index == Insn::kNone && i.reg == kR9 && i.disp > 0) {
                owner = true;
            } else if (owner && checks) {
                if (static_cast<std::uint32_t>(i.disp) == generation) handles.insert(static_cast<std::uint32_t>(lea.RipTarget() - l.table));
                break;
            }
        }
    }
    if (handles.size() != 1) throw fail("read each slot's flashlight and the flashlight's owner off one handle");
    l.handle = *handles.begin();
    std::set<std::uint32_t> counts;
    for (std::size_t k = 0; k + 1 < code.size(); ++k) {
        const Insn& step = code[k];
        const Insn& cmp = code[k + 1];
        if (step.opcode == 0x81 && step.reg == 0 && step.mod == 3 && step.rex_w && step.has_imm && step.imm == l.slotBytes && cmp.opcode == 0x83 &&
            cmp.reg == 7 && cmp.mod == 3 && cmp.has_imm && cmp.imm > 0)
            counts.insert(static_cast<std::uint32_t>(cmp.imm));
    }
    if (counts.size() != 1) throw fail("walk its table of flashlights to one count");
    l.count = *counts.begin();

    // The player's flashlight is the slot whose handle Player::EventHandler names outright, as it attaches the
    // flashlight on "flashlight-on" and puts it away on "flashlight-off" (b77780, b7a591, b7ad17, b7ade2 all name slot 0,
    // 1.6.10721.0105; the player's flashlight update b9e510 and player-flashlight-on? name the same slot).
    const std::uint32_t handler = OnlyFunctionNaming(image, "void __cdecl Player::EventHandler(class Event &)");
    std::set<std::uint32_t> slots;
    for (const auto& [at, target] : image.RipRefsBetween(l.table, l.table + l.count * l.slotBytes)) {
        if ((target - l.table) % l.slotBytes != l.handle) continue;
        if (const auto fn = image.FunctionOf(at); fn && *fn == handler) slots.insert((target - l.table) / l.slotBytes);
    }
    if (slots.size() != 1)
        throw std::runtime_error("Player::EventHandler (+" + Hex(handler) + ") names " + std::to_string(slots.size()) +
                                 " slots of the table of flashlights; one, the player's, was expected");
    l.playerSlot = *slots.begin();

    const std::vector<std::uint32_t> tableRefs = image.RipRefs(l.table);
    std::set<std::uint32_t> directions;
    std::set<std::uint32_t> readers;
    for (const std::uint32_t r : tableRefs)
        if (const auto fn = image.PartOf(r)) readers.insert(fn->first);
    for (const std::uint32_t begin : readers) {
        const auto readerPart = image.PartOf(begin);
        const std::vector<Insn> r = image.DecodeRange(readerPart->first, readerPart->second);
        for (std::size_t k = 0; k < r.size(); ++k) {
            const Insn& test = r[k];
            if (!(test.opcode == 0xF6 && test.reg == 0 && test.has_imm && (test.imm & 0xFF) == bit && test.HasMemory() && test.disp == l.flags)) continue;
            for (std::size_t j = k + 1; j + 1 < r.size() && j <= k + 4; ++j) {
                if (!IsIndexedVec(r[j], Vec::Load, overrideAt)) continue;
                for (std::size_t s = j + 1; s < r.size() && s <= j + 2; ++s)
                    if (IsIndexedVec(r[s], Vec::Store, r[s].disp) && r[s].reg == r[j].reg && r[s].base == r[j].base && r[s].index == r[j].index)
                        directions.insert(static_cast<std::uint32_t>(r[s].disp));
            }
        }
    }
    if (directions.size() != 1)
        throw std::runtime_error(std::to_string(directions.size()) + " places the flashlights' update copies an override direction to; one was expected");
    l.direction = *directions.begin();

    std::set<std::uint32_t> fields;
    for (const std::uint32_t r : tableRefs) {
        const auto fn = image.FunctionOf(r);
        if (!fn || *fn != f.prepareJob) continue;
        const auto jobPart = image.PartOf(r);
        const std::vector<Insn> j = image.DecodeRange(jobPart->first, jobPart->second);
        for (std::size_t k = 0; k + 4 < j.size(); ++k) {
            if (!(IsLea(j[k], kRdx) && j[k].IsRipRelative() && j[k].RipTarget() == l.table)) continue;
            if (ImmediateIn(j, k, kR8) != l.slotBytes * l.count) continue;
            std::size_t call = k + 1;
            while (call < j.size() && call <= k + 3 && !IsCall(j[call])) ++call;
            if (call >= j.size() || !IsCall(j[call])) continue;
            const auto copied = SetterOf(j, call, kRcx);
            const auto from = copied ? CopiedFrom(j[*copied], kRcx) : std::nullopt;
            if (!from) continue;
            for (std::size_t s = call + 1; s < j.size() && s <= call + 3; ++s)
                if (IsStoreQword(j[s], *from) && j[s].disp >= kFrameFieldAtLeast) fields.insert(static_cast<std::uint32_t>(j[s].disp));
        }
    }
    if (fields.size() != 1)
        throw std::runtime_error("PrepareRenderFrameJob keeps " + std::to_string(fields.size()) +
                                 " copies of the table of flashlights in the frame's parameters; one was expected");
    l.frameCopy = *fields.begin();

    // The job names the collector (lea rcx, [collector]) for the job it kicks; the collector reads the copy off its first
    // argument (mov r, [rcx + frameCopy]) before anything changes rcx.
    std::set<std::uint32_t> collectors;
    const auto jobPart = image.PartOf(f.prepareJob);
    for (const Insn& lea : image.DecodeRange(jobPart->first, jobPart->second)) {
        if (!IsLea(lea, kRcx) || !lea.IsRipRelative()) continue;
        const std::uint32_t target = lea.RipTarget();
        const auto entry = image.PartOf(target);
        if (!entry || entry->first != target) continue;
        // The collector's first unwind entry is its prologue alone (3fe9f0 to 3fea4e, 1.6.10721.0105), and the code
        // after it runs on from there; the walk ends at the first call or change of rcx.
        const std::vector<Insn> head = image.DecodeRange(target, target + 0x80);
        for (std::size_t k = 0; k < head.size() && k < 40; ++k) {
            const Insn& i = head[k];
            if (i.opcode == 0x8B && i.rex_w && i.IsMem(kRcx) && i.index == Insn::kNone && i.disp == static_cast<std::int64_t>(l.frameCopy)) {
                collectors.insert(target);
                break;
            }
            if (IsCall(i) || MayWrite(i, kRcx)) break;
        }
    }
    if (collectors.size() != 1)
        throw std::runtime_error("PrepareRenderFrameJob names " + std::to_string(collectors.size()) +
                                 " jobs that read its copy of the table of flashlights off the frame's parameters; one was expected");
    l.collector = *collectors.begin();
}

// The collector draws a slot only while the low bits of its state byte read one value (3feb19 to 3feb20, tlou-ii.exe
// 1.6.10721.0105): the one mask of al, compare of al and conditional jump in the collector's first 0x200 bytes.
void FindDrawnLight(const Image& image, Found& f) {
    Found::Flashlights& l = f.flashlights;
    const std::vector<Insn> code = image.DecodeRange(l.collector, l.collector + 0x200);
    std::set<std::pair<std::uint8_t, std::uint8_t>> tests;
    for (std::size_t k = 0; k + 2 < code.size(); ++k) {
        const Insn& mask = code[k];
        const Insn& cmp = code[k + 1];
        const Insn& branch = code[k + 2];
        const bool andAl = mask.opcode == 0x24 && mask.has_imm;
        const bool cmpAl = cmp.opcode == 0x3C && cmp.has_imm;
        const bool jcc = branch.relative && (branch.opcode == 0x74 || branch.opcode == 0x75 ||
                                             (branch.opcode == 0x0F && branch.map == 1 && (branch.opcode2 == 0x84 || branch.opcode2 == 0x85)));
        if (andAl && cmpAl && jcc) tests.insert({static_cast<std::uint8_t>(mask.imm), static_cast<std::uint8_t>(cmp.imm)});
    }
    if (tests.size() != 1 || (tests.begin()->second & ~tests.begin()->first) != 0)
        throw std::runtime_error("the collector of a frame's lights (+" + Hex(l.collector) + ") tests " + std::to_string(tests.size()) +
                                 " masked state bytes in its first 0x200 bytes; one, the slot's drawn state, was expected");
    l.drawn = Found::Flashlights::Drawn{tests.begin()->first, tests.begin()->second};
}

// The joint getter get-joint-locator calls (1c46960, 1.6.10721.0105) takes an object's animation data from a field
// (call A: mov rax, [rcx + field]; ret), the joint's index by its name's hash (call B, the object in rcx, the hash in
// rdx), and the joint's world locator from the animation data's joint cache (lea rcx, [anim + cache]; mov edx, index;
// call C), 32 bytes: the position, then the turn as a quaternion. Its first unwind entry is the prologue alone, so it
// is read on from its start.
void FindJoints(const Image& image, Found& f) {
    const std::uint32_t native = ScriptFunction(image, "get-joint-locator");
    const auto part = image.PartOf(native);
    if (!part) throw std::runtime_error("get-joint-locator (+" + Hex(native) + ") has no entry in the exception directory");
    std::set<std::uint32_t> callees;
    for (const Insn& i : image.DecodeRange(part->first, part->second))
        if (IsCall(i)) callees.insert(i.target);
    std::vector<Found::Joints> found;
    for (const std::uint32_t callee : callees) {
        const std::vector<Insn> code = image.DecodeRange(callee, callee + 0x100);
        std::vector<std::size_t> calls;
        for (std::size_t k = 0; k < code.size() && k < 60 && calls.size() < 3; ++k)
            if (IsCall(code[k])) calls.push_back(k);
        if (calls.size() != 3) continue;
        const std::vector<Insn> anim = image.DecodeRange(code[calls[0]].target, code[calls[0]].target + 8);
        if (anim.size() < 2 || !(anim[0].opcode == 0x8B && anim[0].rex_w && anim[0].reg == kRax && anim[0].IsMem(kRcx) && anim[0].disp > 0) ||
            anim[1].opcode != 0xC3)
            continue;
        const Insn& cache = code[calls[2] - 2];
        if (!(IsLea(cache, kRcx) && cache.HasMemory() && cache.index == Insn::kNone && cache.base != Insn::kRip && cache.disp > 0)) continue;
        Found::Joints j;
        j.animOf = code[calls[0]].target;
        j.anim = static_cast<std::uint32_t>(anim[0].disp);
        j.indexOf = code[calls[1]].target;
        j.cache = static_cast<std::uint32_t>(cache.disp);
        j.locatorOf = code[calls[2]].target;
        found.push_back(j);
    }
    if (found.size() != 1)
        throw std::runtime_error("get-joint-locator (+" + Hex(native) + ") calls " + std::to_string(found.size()) +
                                 " joint getters that read an object's animation data, a joint's index and its locator; one was expected");
    f.joints = found[0];
}

// player-force-facing/f hands its direction on when it is given one (test rcx, rcx; jne setter; ret), and the setter
// keeps it in one place (vmovups [direction], xmm). The one other function that reads that place is the move
// controller's step that settles which way the player faces as she moves (c34750, tlou-ii.exe 1.6.10721.0105): it
// takes the facing it was handed in r9 when it was handed one, and lets the script's direction replace it. Before its first call it keeps r9 and the float in xmm2 and uses nothing it was
// handed in r8, which is the shape the backend's detour is written to: the detour hands r8 on as it finds it.
void FindMoveFacing(const Image& image, Found& f) {
    const std::uint32_t script = LaidOutScriptFunction(image, kForceFacingScript);
    const auto fail = [&](const std::string& what) { return std::runtime_error(std::string(kForceFacingScript) + " (+" + Hex(script) + ") " + what); };
    const std::vector<Insn> head = image.DecodeRange(script, script + 0x10);
    const bool jne = head.size() >= 3 && head[1].relative && (head[1].opcode == 0x75 || (head[1].opcode == 0x0F && head[1].map == 1 && head[1].opcode2 == 0x85));
    if (!jne || !IsTestSelf(head[0], kRcx) || head[2].opcode != 0xC3) throw fail("is not a test of its argument and a jump to its setter");
    const std::uint32_t setter = head[1].target;
    const auto setterPart = image.PartOf(setter);
    if (!setterPart || setterPart->first != setter) throw fail("jumps to +" + Hex(setter) + ", which starts no function");
    std::set<std::uint32_t> directions;
    for (const Insn& i : image.DecodeRange(setterPart->first, setterPart->second))
        if (IsVecStore(i, i.reg) && i.IsRipRelative()) directions.insert(i.RipTarget());
    if (directions.size() != 1) throw fail("keeps its direction in " + std::to_string(directions.size()) + " places; one was expected");
    const std::uint32_t direction = *directions.begin();
    std::set<std::uint32_t> readers;
    for (const std::uint32_t r : image.RipRefs(direction))
        if (const auto fn = image.FunctionOf(r); fn && *fn != setter) readers.insert(*fn);
    if (readers.size() != 1) throw fail("has its direction (+" + Hex(direction) + ") read by " + std::to_string(readers.size()) + " functions; one was expected");
    const std::uint32_t reader = *readers.begin();
    const auto part = image.PartOf(reader).value();
    const auto refuse = [&](const char* why) { return fail("has its direction read by +" + Hex(reader) + ", which " + why); };
    bool keepsFacing = false, keepsFloat = false;
    for (const Insn& i : image.DecodeRange(part.first, part.second)) {
        if (IsCall(i) || (i.opcode == 0xFF && i.has_modrm && (i.reg & 7) == 2)) break;
        if (i.HasMemory() && (i.base == kR8 || i.index == kR8)) throw refuse("reads through r8 before its first call");
        if (i.vex) {
            // vmovss, vmovups, vmovaps and vmovdqa, as a copy out of xmm2 or a store of it.
            const bool load = i.map == 1 && (i.opcode2 == 0x10 || i.opcode2 == 0x28 || i.opcode2 == 0x6F);
            const bool store = i.map == 1 && (i.opcode2 == 0x11 || i.opcode2 == 0x29 || i.opcode2 == 0x7F);
            if ((load && i.mod == 3 && i.rm == 2) || (store && i.reg == 2)) keepsFloat = true;
            else if (!keepsFloat && i.has_modrm && i.reg == 2) throw refuse("writes xmm2 before keeping it");
            continue;
        }
        if (const auto to = MovDestination(i); to && CopiedFrom(i, *to) == kR9) keepsFacing = true;
        const bool names = i.has_modrm && (i.reg == kR8 || (i.mod == 3 && i.rm == kR8));
        if (names && !Sets(i, kR8) && !IsZeroing(i, kR8)) throw refuse("uses what it was handed in r8 before its first call");
    }
    if (!keepsFacing || !keepsFloat) throw refuse("does not keep r9 and xmm2 before its first call");
    f.moveFacing = reader;
}

}  // namespace uht::nd::found
