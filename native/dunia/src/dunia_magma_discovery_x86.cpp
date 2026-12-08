// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Far Cry 2's Magma HUD crosshair (dunia_magma_discovery.h).

#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#include "dunia_code_x86.h"
#include "dunia_magma_discovery.h"
#include "dunia_pawn_camera_discovery.h"

namespace uht::dunia::magma {
namespace {

using code::DecodeAt;
using code::EntriesOf;
using code::Follow;
using code::Hex;
using code::Ptr32;
using code::RetOf;
using code::Scan;
using code::WholeStrings;

constexpr char kPosState[] = ".?AVPosState@magma@@";
constexpr char kAreaInstance[] = ".?AVAreaInstance@magma@@";
constexpr char kHud[] = "CFCXMainHudUI";
constexpr char kCrosshairName[] = "a_crosshair";
constexpr std::uint32_t kSlots = 64;
// How far a function is read for its end, and how far past the push of the
// crosshair's name its lookup's result is stored.
constexpr std::size_t kMaxBody = 0x2000;
constexpr std::size_t kAfterLookup = 0x40;
constexpr unsigned kEaxReg = 0, kEcxReg = 1, kEspReg = 4;

// A function's bytes from `start` to the two int3s that pad it from the next,
// with 16 zero bytes after for the decoder; nothing when they cannot be read
// or no padding comes within kMaxBody.
std::optional<std::vector<std::uint8_t>> Body(const cameraunlock::memory::Memory& mem, std::uintptr_t start) {
    std::vector<std::uint8_t> out;
    std::array<std::uint8_t, 0x100> chunk{};
    while (out.size() < kMaxBody) {
        if (!mem.Read(start + out.size(), chunk.data(), chunk.size())) return std::nullopt;
        // A pair may straddle the chunks: look again from the last byte before.
        const std::size_t from = out.empty() ? 0 : out.size() - 1;
        out.insert(out.end(), chunk.begin(), chunk.end());
        for (std::size_t i = from; i + 1 < out.size(); ++i) {
            if (out[i] == 0xCC && out[i + 1] == 0xCC) {
                out.resize(i);
                out.resize(i + 16, 0);
                return out;
            }
        }
    }
    return std::nullopt;
}

// Calls `f(offset, hs)` for each instruction of a body read by Body.
template <class F>
void Instructions(const std::vector<std::uint8_t>& body, F f) {
    const std::size_t end = body.size() - 16;
    hde32s hs{};
    for (std::size_t at = 0; at < end; at += hs.len) {
        if (hde32_disasm(body.data() + at, &hs) == 0 || (hs.flags & F_ERROR)) return;
        f(at, hs);
    }
}

// The function each slot of a vtable leads to, through jmp thunks, up to the
// first entry that is not code.
std::vector<std::uintptr_t> Slots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable) {
    std::vector<std::uintptr_t> out;
    for (std::uint32_t k = 0; k < kSlots; ++k) {
        const std::uintptr_t entry = Ptr32(mem, vtable + 4 * k);
        if (!module.InCode(entry)) break;
        out.push_back(Follow(mem, entry));
    }
    return out;
}

// The vtable of the class an RTTI name is for: its type descriptor (the name
// 8 bytes in, in the module's data), the complete object locator naming it at
// offset 0 (signature 0, offset 0, the descriptor at + 12), and the one vtable
// that the locator sits just before.
std::optional<std::uintptr_t> RttiVtable(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& name, std::string& why) {
    const auto names = WholeStrings(mem, module.writable, name);
    if (!names) {
        why = "the module's data cannot be read";
        return std::nullopt;
    }
    if (names->size() != 1) {
        why = "the RTTI name " + name + " is in the module's data " + std::to_string(names->size()) + " times, not once";
        return std::nullopt;
    }
    const auto descriptor = static_cast<std::uint32_t>(names->front() - 8);
    const auto refs = EntriesOf(mem, module, {descriptor});
    if (!refs) {
        why = "the module's constant data cannot be read";
        return std::nullopt;
    }
    std::vector<std::uintptr_t> locators;
    for (const std::uintptr_t r : *refs)
        if (r >= 12 && Ptr32(mem, r - 12) == 0 && Ptr32(mem, r - 8) == 0) locators.push_back(r - 12);
    if (locators.size() != 1) {
        why = name + " has " + std::to_string(locators.size()) + " complete object locators at offset 0, not one";
        return std::nullopt;
    }
    const auto vtables = EntriesOf(mem, module, {static_cast<std::uint32_t>(locators.front())});
    if (!vtables) {
        why = "the module's constant data cannot be read";
        return std::nullopt;
    }
    if (vtables->size() != 1) {
        why = name + "'s object locator is before " + std::to_string(vtables->size()) + " vtables, not one";
        return std::nullopt;
    }
    return vtables->front() + 4;
}

// A store of a word into an object: through a register other than esp and ebp
// (the stack's), at a positive 8- or 32-bit displacement. Its displacement.
// Far Cry 2's interpolation keeps `this` on the stack and stores through edx,
// so the base is not required to be ecx.
std::optional<std::uint32_t> WordStore(const hde32s& hs) {
    constexpr std::uint8_t kEbpReg = 5;
    if (!(hs.flags & F_PREFIX_66) || hs.opcode != 0x89 || hs.modrm_rm == kEspReg || hs.modrm_rm == kEbpReg)
        return std::nullopt;
    if (hs.modrm_mod == 1 && static_cast<std::int8_t>(hs.disp.disp8) > 0) return hs.disp.disp8;
    if (hs.modrm_mod == 2 && static_cast<std::int32_t>(hs.disp.disp32) > 0) return hs.disp.disp32;
    return std::nullopt;
}

// Whether an instruction may write general register `r`: the moves, loads
// and arithmetic that name it as their destination, pop, inc, dec, xchg and
// a call (which spoils eax, ecx and edx). Anything else is taken to leave it.
bool MayWrite(const hde32s& hs, unsigned r) {
    constexpr unsigned kEdxReg = 2;
    const std::uint8_t op = hs.opcode;
    const bool modrm = (hs.flags & F_MODRM) != 0;
    if (op == 0xE8 || (op == 0xFF && hs.modrm_reg == 2)) return r == kEaxReg || r == kEcxReg || r == kEdxReg;
    if (op == 0x0F) return modrm && hs.modrm_reg == r;
    if ((op & 0xF8) == 0xB8 || (op & 0xF8) == 0x58 || (op & 0xF8) == 0x40 || (op & 0xF8) == 0x48 || (op & 0xF8) == 0x90)
        return static_cast<unsigned>(op & 7) == r;
    if (!modrm) return false;
    // op reg, r/m: the reg field is written (cmp 3B and test 85 are not).
    if (op == 0x8B || op == 0x8D || op == 0x03 || op == 0x0B || op == 0x13 || op == 0x1B || op == 0x23 || op == 0x2B || op == 0x33 ||
        op == 0x87 || op == 0x69 || op == 0x6B)
        return hs.modrm_reg == r || (op == 0x87 && hs.modrm_mod == 3 && hs.modrm_rm == r);
    // op r/m, reg or op r/m, imm: the r/m field, when it is a register.
    if (hs.modrm_mod != 3 || hs.modrm_rm != r) return false;
    if (op == 0x83 || op == 0x81 || op == 0x80) return hs.modrm_reg != 7;
    if (op == 0xF7 || op == 0xF6) return hs.modrm_reg >= 2;
    return op == 0x89 || op == 0x01 || op == 0x09 || op == 0x11 || op == 0x19 || op == 0x21 || op == 0x29 || op == 0x31 ||
           op == 0xC7 || op == 0xC1 || op == 0xD1 || op == 0xD3 || op == 0xFF;
}

}  // namespace

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    CrosshairX86 c;
    std::string why;

    // 1. PosState's interpolation: the one ret 4 function of its vtable that
    //    writes two words two bytes apart.
    const auto pos = RttiVtable(mem, module, kPosState, why);
    if (!pos) return {std::nullopt, why};
    c.posVtable = *pos;
    const std::vector<std::uintptr_t> posSlots = Slots(mem, module, c.posVtable);
    int interpolations = 0;
    for (std::uint32_t k = 0; k < posSlots.size(); ++k) {
        if (RetOf(mem, posSlots[k], kMaxBody) != std::uint16_t{4}) continue;
        const auto body = Body(mem, posSlots[k]);
        if (!body) continue;
        std::set<std::uint32_t> stores;
        Instructions(*body, [&](std::size_t, const hde32s& hs) {
            if (const auto d = WordStore(hs)) stores.insert(*d);
        });
        std::vector<std::uint32_t> pairs;
        for (const std::uint32_t d : stores)
            if (stores.count(d + 2)) pairs.push_back(d);
        if (pairs.empty()) continue;
        if (pairs.size() != 1)
            return {std::nullopt, "slot " + std::to_string(k) + " of " + std::string(kPosState) + "'s vtable writes " +
                                      std::to_string(pairs.size()) + " pairs of words two bytes apart, not one"};
        ++interpolations;
        c.interpolateSlot = k;
        c.interpolate = posSlots[k];
        c.place = pairs.front();
    }
    if (interpolations != 1)
        return {std::nullopt, std::to_string(interpolations) + " functions of " + std::string(kPosState) +
                                  "'s vtable end in ret 4 and write two words two bytes apart, not one"};

    // 2. Where an area instance keeps its state: the one function of its
    //    vtable that loads ecx from [ecx + d], then the state's vtable, and
    //    jumps on through that at the interpolation's slot.
    const auto area = RttiVtable(mem, module, kAreaInstance, why);
    if (!area) return {std::nullopt, why};
    c.areaVtable = *area;
    const std::vector<std::uintptr_t> areaSlots = Slots(mem, module, c.areaVtable);
    const std::uint32_t slotDisp = 4 * c.interpolateSlot;
    // [reg+disp] with no index, not absolute: the displacement, 0 for [reg].
    const auto disp = [](const hde32s& hs) -> std::optional<std::int32_t> {
        if (hs.modrm_mod == 3 || hs.modrm_rm == kEspReg || (hs.modrm_mod == 0 && hs.modrm_rm == 5)) return std::nullopt;
        if (hs.modrm_mod == 1) return static_cast<std::int8_t>(hs.disp.disp8);
        if (hs.modrm_mod == 2) return static_cast<std::int32_t>(hs.disp.disp32);
        return 0;
    };
    const auto dispIs = [&](const hde32s& hs, std::int32_t d) { return disp(hs) == std::optional<std::int32_t>{d}; };
    int handOns = 0;
    for (std::uint32_t k = 0; k < areaSlots.size(); ++k) {
        const auto body = Body(mem, areaSlots[k]);
        if (!body) continue;
        // ecx is `this` until written; the state is loaded from it once, then
        // its vtable, then the entry, each register dropped when written again.
        bool thisInEcx = true;
        std::optional<std::int32_t> state;
        std::optional<unsigned> vtableReg, entryReg;
        bool done = false, handsOn = false;
        Instructions(*body, [&](std::size_t, const hde32s& hs) {
            if (done) return;
            const bool load = !(hs.flags & F_PREFIX_66) && hs.opcode == 0x8B;
            const bool jmp = hs.opcode == 0xFF && hs.modrm_reg == 4;
            if (hs.opcode == 0xC2 || hs.opcode == 0xC3 || hs.opcode == 0xE9 || hs.opcode == 0xEB || jmp) {
                done = true;
                handsOn = state && ((jmp && hs.modrm_mod == 3 && entryReg && hs.modrm_rm == *entryReg) ||
                                    (jmp && vtableReg && hs.modrm_rm == *vtableReg && dispIs(hs, static_cast<std::int32_t>(slotDisp))));
                return;
            }
            if (load && thisInEcx && !state && hs.modrm_reg == kEcxReg && hs.modrm_rm == kEcxReg && disp(hs) && *disp(hs) > 0) {
                thisInEcx = false;
                state = disp(hs);
                return;
            }
            if (load && state && !vtableReg && hs.modrm_rm == kEcxReg && dispIs(hs, 0) && hs.modrm_reg != kEcxReg) {
                vtableReg = hs.modrm_reg;
                return;
            }
            if (load && vtableReg && !entryReg && hs.modrm_rm == *vtableReg && dispIs(hs, static_cast<std::int32_t>(slotDisp)) &&
                hs.modrm_reg != *vtableReg && hs.modrm_reg != kEcxReg) {
                entryReg = hs.modrm_reg;
                return;
            }
            if (MayWrite(hs, kEcxReg)) {
                if (!state) thisInEcx = false;
                else done = true;
            }
            if ((vtableReg && MayWrite(hs, *vtableReg)) || (entryReg && MayWrite(hs, *entryReg))) done = true;
        });
        if (!handsOn) continue;
        ++handOns;
        c.areaSlot = k;
        c.instanceState = static_cast<std::uint32_t>(*state);
    }
    if (handOns != 1)
        return {std::nullopt, std::to_string(handOns) + " functions of " + std::string(kAreaInstance) +
                                  "'s vtable load a state from their object and jump on through its vtable at +" + Hex(slotDisp) + ", not one"};

    // 3. The HUD's field holding the crosshair: the store of eax that first
    //    follows a push of the crosshair's name.
    const auto names = WholeStrings(mem, module.readonly, kCrosshairName);
    if (!names) return {std::nullopt, "the module's constant data cannot be read"};
    if (names->size() != 1)
        return {std::nullopt, std::string("the name ") + kCrosshairName + " is in the module's constant data " + std::to_string(names->size()) +
                                  " times, not once"};
    std::array<std::uint8_t, 5> push{0x68};
    const auto nameAt = static_cast<std::uint32_t>(names->front());
    std::memcpy(push.data() + 1, &nameAt, 4);
    std::vector<std::uintptr_t> pushedAt;
    if (!Scan(mem, module.code, push.size(), [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n, std::size_t limit) {
            for (std::size_t i = 0; i < limit && i + push.size() <= n; ++i)
                if (b[i] == 0x68 && std::memcmp(b + i, push.data(), push.size()) == 0) pushedAt.push_back(at + i);
        }))
        return {std::nullopt, "the module's code cannot be read"};
    std::set<std::uint32_t> fields;
    for (const std::uintptr_t p : pushedAt) {
        hde32s hs{};
        for (std::uintptr_t at = p + push.size(); at < p + push.size() + kAfterLookup && DecodeAt(mem, at, hs); at += hs.len) {
            if (hs.opcode == 0xC2 || hs.opcode == 0xC3) break;
            if ((hs.flags & F_PREFIX_66) || hs.opcode != 0x89 || hs.modrm_mod != 2 || hs.modrm_rm == kEspReg) continue;
            if (hs.modrm_reg == kEaxReg) fields.insert(hs.disp.disp32);
            break;
        }
    }
    if (fields.size() != 1)
        return {std::nullopt, std::to_string(pushedAt.size()) + " pushes of " + kCrosshairName + " are followed by stores of eax into " +
                                  std::to_string(fields.size()) + " different fields, not one"};
    c.crosshairField = *fields.begin();

    // 4. The HUD's per-frame update: the one ret 4 function of its vtable that
    //    calls a function loading that field.
    const pawn::ClassResultX86 hud = pawn::FindClassX86(mem, module, kHud);
    if (!hud.found) return {std::nullopt, hud.why};
    c.hudVtable = hud.found->vtable;
    const std::vector<std::uintptr_t> hudSlots = Slots(mem, module, c.hudVtable);
    std::map<std::uintptr_t, bool> loaders;
    const auto loadsField = [&](std::uintptr_t fn) {
        if (const auto known = loaders.find(fn); known != loaders.end()) return known->second;
        bool loads = false;
        if (const auto body = Body(mem, fn))
            Instructions(*body, [&](std::size_t, const hde32s& hs) {
                if (!(hs.flags & F_PREFIX_66) && hs.opcode == 0x8B && hs.modrm_mod == 2 && hs.modrm_rm != kEspReg && hs.disp.disp32 == c.crosshairField)
                    loads = true;
            });
        loaders[fn] = loads;
        return loads;
    };
    int updates = 0;
    for (std::uint32_t k = 0; k < hudSlots.size(); ++k) {
        if (RetOf(mem, hudSlots[k], kMaxBody) != std::uint16_t{4}) continue;
        const auto body = Body(mem, hudSlots[k]);
        if (!body) continue;
        bool calls = false;
        Instructions(*body, [&](std::size_t at, const hde32s& hs) {
            if (calls || hs.opcode != 0xE8) return;
            const std::uintptr_t target =
                static_cast<std::uintptr_t>(static_cast<std::intptr_t>(hudSlots[k] + at + hs.len) + static_cast<std::int32_t>(hs.imm.imm32));
            if (module.InCode(target) && loadsField(Follow(mem, target))) calls = true;
        });
        if (!calls) continue;
        ++updates;
        c.hudSlot = k;
        c.hudUpdate = hudSlots[k];
    }
    if (updates != 1)
        return {std::nullopt, std::to_string(updates) + " functions of " + std::string(kHud) + "'s vtable end in ret 4 and call one loading its field " +
                                  Hex(c.crosshairField) + ", not one"};
    return {c, {}};
}

std::vector<std::string> DescribeX86(const CrosshairX86& c, std::uintptr_t base) {
    char a[256], b[256], i[256];
    std::snprintf(a, sizeof(a), "magma: PosState vtable RVA 0x%zx, its interpolation in slot %u at RVA 0x%zx, x at +0x%x and y at +0x%x",
                  static_cast<std::size_t>(c.posVtable - base), c.interpolateSlot, static_cast<std::size_t>(c.interpolate - base), c.place,
                  c.place + 2);
    std::snprintf(b, sizeof(b), "magma: CFCXMainHudUI vtable RVA 0x%zx, its update in slot %u at RVA 0x%zx, the crosshair's area instance at +0x%x",
                  static_cast<std::size_t>(c.hudVtable - base), c.hudSlot, static_cast<std::size_t>(c.hudUpdate - base), c.crosshairField);
    std::snprintf(i, sizeof(i), "magma: AreaInstance vtable RVA 0x%zx hands on to the state's interpolation in slot %u, the state at +0x%x",
                  static_cast<std::size_t>(c.areaVtable - base), c.areaSlot, c.instanceState);
    return {a, i, b};
}

}  // namespace uht::dunia::magma
