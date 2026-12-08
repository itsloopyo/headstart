// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include <hde/hde32.h>

namespace uht::ue2 {
namespace {

// A wrapper puts at most this many instructions (loading `this` and its
// vtable) between the lookup and the push of its result.
constexpr int kBetween = 4;
// BioShock Remastered loads the vtable and `this` after the push.
constexpr int kAfterPush = 3;
// The winner must have this many sites, and this many times as many as any
// pair with another lookup. The same lookup can feed a second dispatcher
// (BioShock 2 has one at +0x8 for a third of its wrappers), which is logged.
constexpr int kMinVotes = 40;
constexpr int kMargin = 3;

constexpr std::uint8_t kCallRel = 0xE8;
constexpr std::uint32_t kCallRelBytes = 5;

// Where the direct call at `at` goes.
std::uint32_t CallTarget(const source::Image& image, std::uint32_t at) { return at + kCallRelBytes + image.Read<std::uint32_t>(at + 1); }

// The target of a direct call at `at`, when both it and the call lie in code.
std::optional<std::uint32_t> CodeCallTarget(const source::Image& image, std::uint32_t at) {
    if (!image.InCode(at) || !image.InCode(at + kCallRelBytes)) return std::nullopt;
    const std::uint32_t target = CallTarget(image, at);
    if (!image.InCode(target)) return std::nullopt;
    return target;
}

std::string Hex(std::uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%x", v);
    return buf;
}

bool WritesEax(const hde32s& h) {
    const std::uint8_t op = h.opcode;
    const bool modrmReg = (h.flags & F_MODRM) && h.modrm_reg == 0;
    // mov eax, r/m32; lea eax, m; pop eax; mov eax, imm32; xor/and/or/add/sub eax, r/m32
    if ((op == 0x8B || op == 0x8D || op == 0x03 || op == 0x2B || op == 0x33 || op == 0x0B || op == 0x23) && modrmReg) return true;
    if (op == 0x58 || op == 0xB8 || op == 0xA1) return true;
    // mov r/m32, eax only reads it; any other register-direct write to eax.
    if ((op == 0x89 || op == 0x31 || op == 0x01) && (h.flags & F_MODRM) && h.modrm_mod == 3 && h.modrm_rm == 0) return true;
    return false;
}

// The function holding `at`: the nearest `push ebp; mov ebp,esp` after
// padding or a return within 0x1000 bytes before it whose walk gets past it.
std::optional<std::pair<std::uint32_t, source::Walk>> FunctionAround(const source::Image& image, std::uint32_t at) {
    for (std::uint32_t entry = at; entry + 0x1000 > at && image.InCode(entry - 1); --entry) {
        if (image.Read<std::uint8_t>(entry) != 0x55 || image.Read<std::uint8_t>(entry + 1) != 0x8B || image.Read<std::uint8_t>(entry + 2) != 0xEC) continue;
        const std::uint8_t before = image.Read<std::uint8_t>(entry - 1);
        if (before != 0xCC && before != 0xC3 && before != 0x90 && !(image.InCode(entry - 3) && image.Read<std::uint8_t>(entry - 3) == 0xC2)) continue;
        source::Walk w;
        try {
            w = source::WalkFunction(image, entry, 0x1000);
        } catch (const std::runtime_error&) {
            continue;
        }
        if (w.end > at) return std::pair{entry, std::move(w)};
    }
    return std::nullopt;
}

// Function entries: every direct call's target.
std::set<std::uint32_t> CallTargets(const source::Image& image) {
    std::set<std::uint32_t> entries;
    for (const std::uint32_t at : image.FindAll(&kCallRel, 1)) {
        const std::optional<std::uint32_t> called = CodeCallTarget(image, at);
        if (!called) continue;
        const std::uint32_t target = *called;
        entries.insert(target);
        // An incrementally linked image calls through a jump thunk.
        if (image.InCode(target + 5) && image.Read<std::uint8_t>(target) == 0xE9) {
            const std::uint32_t thunked = target + 5 + image.Read<std::uint32_t>(target + 1);
            if (image.InCode(thunked)) entries.insert(thunked);
        }
    }
    return entries;
}

// The walk of the nearest entry before `ref` whose walk reaches it and holds
// `value` as an immediate or displacement; none when no entry within 0x1000
// bytes does.
std::optional<std::pair<std::uint32_t, source::Walk>> Enclosing(const source::Image& image, const std::set<std::uint32_t>& entries,
                                                                 std::uint32_t ref, std::uint32_t value) {
    for (auto it = entries.upper_bound(ref); it != entries.begin();) {
        const std::uint32_t entry = *--it;
        if (ref - entry > 0x1000) break;
        // A call target can be data a stray E8 byte points into; one that
        // does not decode is not the function.
        source::Walk w;
        try {
            w = source::WalkFunction(image, entry, 0x1000);
        } catch (const std::runtime_error&) {
            continue;
        }
        if (w.end <= ref || !w.immediates.contains(value)) continue;
        return std::pair{entry, std::move(w)};
    }
    return std::nullopt;
}

}  // namespace

std::vector<std::uint32_t> FindSwfSetVariable(const source::Image& image) {
    // Both messages end in a newline in the game's data.
    const std::uint32_t noPath = image.String("error: NULL path_to_var passed to set_variable()\n");
    const std::uint32_t noValue = image.String("error: NULL passed to set_variable('%s', NULL)\n");
    if (!noPath || !noValue) return {};
    std::uint8_t push[5] = {0x68};
    std::memcpy(push + 1, &noPath, 4);
    std::set<std::uint32_t> found;
    for (const std::uint32_t at : image.FindAll(push, sizeof(push))) {
        if (!image.InCode(at)) continue;
        const auto holder = FunctionAround(image, at);
        if (!holder) continue;
        // Decoded on past its early returns (each message ends one) to the
        // int3 padding after it: the direct calls in order, leaving out the
        // log call after each message's push.
        std::vector<std::uint32_t> calls;
        bool afterMessage = false, sawValue = false;
        for (std::uint32_t pc = holder->first; pc < holder->first + 0x400 && image.InCode(pc + 15);) {
            if (image.Read<std::uint8_t>(pc) == 0xCC) break;
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(pc), &h);
            if (!len || (h.flags & F_ERROR)) break;
            if (h.opcode == 0x68 && (h.imm.imm32 == noPath || h.imm.imm32 == noValue)) {
                afterMessage = true;
                sawValue |= h.imm.imm32 == noValue;
            }
            if (h.opcode == 0xE8) {
                if (!afterMessage) calls.push_back(pc + len + h.imm.imm32);
                afterMessage = false;
            }
            pc += len;
        }
        if (!sawValue) continue;
        if (calls.size() >= 2 && calls[0] == calls[1]) found.insert(holder->first);
    }
    return {found.begin(), found.end()};
}

ProcessEventSlot FindProcessEventSlot(const source::Image& image) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> votes;
    for (const std::uint32_t at : image.FindAll(&kCallRel, 1)) {
        const std::optional<std::uint32_t> lookup = CodeCallTarget(image, at);
        if (!lookup) continue;
        const std::uint32_t target = *lookup;
        std::uint32_t pc = at + kCallRelBytes;
        int pushedAt = -1;
        // The last `mov reg, [reg2 + disp]` after the push, for a call through
        // that register (BioShock 2's: mov eax, [edx + 0xc]; mov ecx, esi; call eax).
        int loadedReg = -1;
        std::uint32_t loadedDisp = 0;
        for (int n = 0; n <= kBetween + kAfterPush; ++n) {
            if (!image.InCode(pc) || !image.InCode(pc + 15)) break;
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(pc), &h);
            if (!len || (h.flags & F_ERROR)) break;
            if (pushedAt < 0) {
                if (h.opcode == 0x50 && len == 1) {
                    pushedAt = n;
                } else if (n >= kBetween || WritesEax(h) || h.opcode == 0xE8 || h.opcode == 0xFF || h.opcode == 0xC3 || h.opcode == 0xC2) {
                    break;
                }
            } else {
                // call dword ptr [reg + disp]
                if (h.opcode == 0xFF && (h.flags & F_MODRM) && h.modrm_reg == 2 && (h.modrm_mod == 1 || h.modrm_mod == 2) &&
                    h.modrm_rm != 4) {
                    const std::uint32_t disp = h.modrm_mod == 1 ? static_cast<std::uint32_t>(static_cast<std::int8_t>(h.disp.disp8)) : h.disp.disp32;
                    if (disp < 0x1000 && disp % 4 == 0) ++votes[{target, disp}];
                    break;
                }
                // call reg, loaded from the vtable just before
                if (h.opcode == 0xFF && (h.flags & F_MODRM) && h.modrm_reg == 2 && h.modrm_mod == 3) {
                    if (h.modrm_rm == loadedReg && loadedDisp < 0x1000 && loadedDisp % 4 == 0) ++votes[{target, loadedDisp}];
                    break;
                }
                if (h.opcode == 0x8B && (h.flags & F_MODRM) && (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm != 4) {
                    loadedReg = h.modrm_reg;
                    loadedDisp = h.modrm_mod == 1 ? static_cast<std::uint32_t>(static_cast<std::int8_t>(h.disp.disp8)) : h.disp.disp32;
                } else if ((h.opcode == 0x8B && (h.flags & F_MODRM) && h.modrm_reg == loadedReg) ||
                           (h.opcode == 0x89 && (h.flags & F_MODRM) && h.modrm_mod == 3 && h.modrm_rm == loadedReg)) {
                    loadedReg = -1;  // overwritten by another move
                }
                // Only moves (`this` and its vtable) come between the push and the call.
                const bool load = (h.opcode == 0x8B && (h.flags & F_MODRM)) || h.opcode == 0x89;
                if (!load || n - pushedAt >= kAfterPush) break;
            }
            pc += len;
        }
    }
    ProcessEventSlot best;
    for (const auto& [key, n] : votes)
        if (n > best.votes) {
            best.findFunction = key.first;
            best.offset = key.second;
            best.votes = n;
        }
    for (const auto& [key, n] : votes) {
        if (key.first != best.findFunction && n > best.runnerUp) best.runnerUp = n;
        if (key.first == best.findFunction && key.second != best.offset && n > best.siblingVotes) {
            best.sibling = key.second;
            best.siblingVotes = n;
        }
    }
    if (best.votes < kMinVotes || best.votes < kMargin * best.runnerUp)
        throw std::runtime_error("no lookup-then-virtual-call pair stands out as FindFunctionChecked and ProcessEvent (best " +
                                 std::to_string(best.votes) + " sites, next " + std::to_string(best.runnerUp) + ")");
    return best;
}

std::vector<Constructor> FindConstructors(const source::Image& image, const char* typeName, std::uint16_t minPops) {
    const std::set<std::uint32_t> entries = CallTargets(image);
    std::vector<Constructor> out;
    for (const std::uint32_t vtable : image.Vtables(typeName)) {
        for (const std::uint32_t ref : image.FindAll(&vtable, sizeof(vtable))) {
            // mov dword ptr [reg], imm32
            if (!image.InCode(ref - 2) || image.Read<std::uint8_t>(ref - 2) != 0xC7) continue;
            const std::uint8_t modrm = image.Read<std::uint8_t>(ref - 1);
            if ((modrm & 0xF8) != 0 || (modrm & 7) == 4 || (modrm & 7) == 5) continue;
            if (const auto found = Enclosing(image, entries, ref, vtable))
                for (const std::uint16_t pops : found->second.returns)
                    if (pops >= minPops) out.push_back({found->first, pops});
        }
    }
    return out;
}

std::vector<std::uint32_t> FindReaders(const source::Image& image, std::uint32_t offset, std::uint16_t pops) {
    const std::set<std::uint32_t> entries = CallTargets(image);
    std::set<std::uint32_t> out;
    for (const std::uint32_t ref : image.FindAll(&offset, sizeof(offset))) {
        // mov r32, dword ptr [reg+disp32]
        if (!image.InCode(ref - 2) || image.Read<std::uint8_t>(ref - 2) != 0x8B) continue;
        const std::uint8_t modrm = image.Read<std::uint8_t>(ref - 1);
        if ((modrm >> 6) != 2 || (modrm & 7) == 4) continue;
        if (const auto found = Enclosing(image, entries, ref, offset); found && found->second.returns.contains(pops)) out.insert(found->first);
    }
    return {out.begin(), out.end()};
}

std::vector<std::string> Describe(const ProcessEventSlot& slot, const source::Image& image) {
    return {"ProcessEvent: vtable +" + Hex(slot.offset) + ", called with FindFunctionChecked (RVA " +
            Hex(slot.findFunction - image.Base()) + ")'s result at " + std::to_string(slot.votes) +
            " sites; another lookup's best pair has " + std::to_string(slot.runnerUp) +
            (slot.siblingVotes ? "; the same lookup also feeds vtable +" + Hex(slot.sibling) + " at " + std::to_string(slot.siblingVotes) + " sites" : "")};
}

}  // namespace uht::ue2
