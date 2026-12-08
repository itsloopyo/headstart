// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gate_recipes.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

namespace uht::criterion::gate_recipes {

using namespace scan;

namespace {

bool Framed(const Run& r, std::size_t at) {
    return at + 3 <= r.size && r.bytes[at] == 0x55 && r.bytes[at + 1] == 0x8B && r.bytes[at + 2] == 0xEC;
}

// The end of the function starting at `start`: its first ret (C3, or C2 nn 00)
// followed by int3 padding, the next function's push ebp; mov ebp, esp, or a
// switch's jump table (a dword pointing back into the function). The bytes
// are not decoded, as in scan::FramedAround. False when no such ret lies
// within 0x4000 bytes.
bool EndOf(const Run& r, std::size_t start, std::size_t& end) {
    for (std::size_t k = start; k + 1 < r.size && k < start + 0x4000; ++k) {
        std::size_t next = 0;
        if (r.bytes[k] == 0xC3) next = k + 1;
        else if (r.bytes[k] == 0xC2 && k + 3 < r.size && r.bytes[k + 2] == 0x00) next = k + 3;
        else continue;
        bool table = false;
        if (next + 4 <= r.size) {
            const std::uint32_t entry = U32(r, next);
            table = entry >= r.base + start && entry < r.base + k;
        }
        if (r.bytes[next] == 0xCC || Framed(r, next) || table) {
            end = k;
            return true;
        }
    }
    return false;
}

// The calls (E8 rel32) in [from, to) of `r` to a place in `r`, by target.
std::vector<std::size_t> CallsIn(const Run& r, std::size_t from, std::size_t to) {
    std::vector<std::size_t> targets;
    for (std::size_t k = from; k + 5 <= to; ++k) {
        if (r.bytes[k] != 0xE8) continue;
        const std::int64_t target = static_cast<std::int64_t>(k) + 5 + static_cast<std::int32_t>(U32(r, k + 1));
        if (target >= 0 && target < static_cast<std::int64_t>(r.size)) targets.push_back(static_cast<std::size_t>(target));
    }
    return targets;
}

// The vtables the code in [from, to) of `r` sets: mov dword [reg], imm32
// (C7, a ModRM of 00 to 07 but for esp and ebp, imm32) where the imm32 lies
// in the image outside `r` and its first dword is an address in `r`.
std::vector<std::uint32_t> VtablesSet(const std::vector<Run>& runs, const Run& r, std::size_t from, std::size_t to) {
    std::vector<std::uint32_t> set;
    for (std::size_t k = from; k + 6 <= to; ++k) {
        if (r.bytes[k] != 0xC7 || r.bytes[k + 1] > 7 || r.bytes[k + 1] == 4 || r.bytes[k + 1] == 5) continue;
        const std::uint32_t vtable = U32(r, k + 2);
        const Run* table = RunOf(runs, vtable, 4);
        if (!table || table == &r) continue;
        const std::uint32_t first = U32(*table, vtable - table->base);
        if (first < r.base || first - r.base >= r.size) continue;
        if (std::find(set.begin(), set.end(), vtable) == set.end()) set.push_back(vtable);
    }
    return set;
}

}  // namespace

std::uintptr_t PushedStringStore(const std::vector<Run>& runs, std::string_view text, const Pattern& store, std::size_t window) {
    const std::uintptr_t string = StringOnce(runs, text);
    Pattern push = {0x68};
    for (const int b : AddressBytes(string)) push.push_back(b);
    const std::vector<std::uintptr_t> pushes = FindAll(runs, push);
    if (pushes.size() != 1)
        throw std::runtime_error("the code pushes \"" + std::string(text) + "\" (at " + Hex(string) + ") " + std::to_string(pushes.size()) +
                                 " times, not once");
    const Run* run = RunOf(runs, pushes[0], push.size());
    const std::size_t from = pushes[0] - run->base + push.size();
    for (std::size_t at = from; at < from + window && at + store.size() + 4 <= run->size; ++at)
        if (MatchesAt(*run, at, store)) return U32(*run, at + store.size());
    throw std::runtime_error("no store follows the push of \"" + std::string(text) + "\" at " + Hex(pushes[0]) + " within " +
                             std::to_string(window) + " bytes");
}

FlagWord SetAndClearedBits(const std::vector<Run>& runs, std::uint32_t mask) {
    // or dword [address], bit (83 0D address bit); and dword [address], ~bit
    // (83 25 address ~bit). Only single bits from 0 to 6 count: the imm8 is
    // sign-extended, so a byte with bit 7 set names the top 25 bits at once.
    struct Bits {
        std::uint32_t set = 0, cleared = 0;
    };
    std::vector<std::pair<std::uint32_t, Bits>> words;
    const auto single = [](std::uint8_t b) { return b != 0 && (b & (b - 1)) == 0; };
    for (const Run& r : runs) {
        if (r.writable) continue;
        for (std::size_t k = 0; k + 7 <= r.size; ++k) {
            if (r.bytes[k] != 0x83 || (r.bytes[k + 1] != 0x0D && r.bytes[k + 1] != 0x25)) continue;
            const std::uint32_t address = U32(r, k + 2);
            const bool sets = r.bytes[k + 1] == 0x0D;
            const std::uint8_t bit = sets ? r.bytes[k + 6] : static_cast<std::uint8_t>(~r.bytes[k + 6]);
            if (!single(bit) || bit >= 0x80 || !RunOf(runs, address, 4)) continue;
            auto it = std::find_if(words.begin(), words.end(), [&](const auto& word) { return word.first == address; });
            if (it == words.end()) it = words.insert(words.end(), {address, Bits{}});
            (sets ? it->second.set : it->second.cleared) |= bit;
        }
    }
    std::vector<FlagWord> found;
    for (const auto& [address, bits] : words)
        if (bits.set & bits.cleared) found.push_back({address, bits.set & bits.cleared});
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " dwords in the game have bits the code sets and clears one at a time " +
                                 "(or dword [x], bit and and dword [x], ~bit), not one");
    if (mask & ~found[0].bits)
        throw std::runtime_error("the mask " + Hex(mask) + " names bits the code does not set and clear in the flag word at " +
                                 Hex(found[0].address) + " (it does " + Hex(found[0].bits) + ")");
    return found[0];
}

std::uintptr_t FunctionStore(const std::vector<Run>& runs, std::string_view text) {
    const std::uintptr_t named = NamedOnce(runs, text);
    const Run& r = *RunOf(runs, named, 4);
    const Function fn = FramedAround(r, named - r.base, "the code naming \"" + std::string(text) + "\"");
    // mov [address], r32 (89, a ModRM of 05 + reg * 8) or mov [address], eax
    // (A3), to an address outside the function's own section.
    std::vector<std::uint32_t> stored;
    for (std::size_t k = fn.start; k + 5 <= fn.end; ++k) {
        std::size_t at = 0;
        if (r.bytes[k] == 0x89 && k + 6 <= fn.end && (r.bytes[k + 1] & 0xC7) == 0x05) at = k + 2;
        else if (r.bytes[k] == 0xA3) at = k + 1;
        else continue;
        const std::uint32_t address = U32(r, at);
        const Run* target = RunOf(runs, address, 4);
        if (!target || target == &r) continue;
        if (std::find(stored.begin(), stored.end(), address) == stored.end()) stored.push_back(address);
    }
    if (stored.size() != 1)
        throw std::runtime_error("the function at " + Hex(r.base + fn.start) + " naming \"" + std::string(text) + "\" stores to " +
                                 std::to_string(stored.size()) + " values of the game's, not one");
    return stored[0];
}

MadeClass MostMadeClass(const std::vector<Run>& runs, std::string_view text) {
    const std::string named = "\"" + std::string(text) + "\"";
    const std::uintptr_t string = StringOnce(runs, text);
    const std::vector<std::uintptr_t> refs = FindAll(runs, AddressBytes(string));
    if (refs.empty()) throw std::runtime_error("nothing in the game names " + named + " (at " + Hex(string) + ")");
    const Run& r = *RunOf(runs, refs[0], 4);
    const std::size_t start = FramedAround(r, refs[0] - r.base, "the code naming " + named).start;
    std::size_t end = 0;
    if (!EndOf(r, start, end)) throw std::runtime_error("the function at " + Hex(r.base + start) + " naming " + named + " has no end");
    for (const std::uintptr_t ref : refs)
        if (RunOf(runs, ref, 4) != &r || ref - r.base < start || ref - r.base >= end)
            throw std::runtime_error("the game names " + named + " at " + Hex(ref) + ", outside the function at " + Hex(r.base + start) +
                                     " that names it at " + Hex(refs[0]));
    struct Made {
        std::uint32_t vtable;
        int calls;
    };
    std::vector<Made> made;
    for (const std::size_t maker : CallsIn(r, start, end)) {
        std::size_t makerEnd = 0;
        if (!EndOf(r, maker, makerEnd)) continue;
        std::vector<std::size_t> constructors;
        std::uint32_t vtable = 0;
        for (const std::size_t callee : CallsIn(r, maker, makerEnd)) {
            std::size_t calleeEnd = 0;
            if (std::find(constructors.begin(), constructors.end(), callee) != constructors.end() || !EndOf(r, callee, calleeEnd)) continue;
            const std::vector<std::uint32_t> set = VtablesSet(runs, r, callee, calleeEnd);
            if (set.size() != 1) continue;
            constructors.push_back(callee);
            vtable = set[0];
        }
        if (constructors.size() != 1) continue;
        auto it = std::find_if(made.begin(), made.end(), [&](const Made& m) { return m.vtable == vtable; });
        if (it == made.end()) it = made.insert(made.end(), {vtable, 0});
        ++it->calls;
    }
    std::sort(made.begin(), made.end(), [](const Made& a, const Made& b) { return a.calls > b.calls; });
    std::string seen;
    for (const Made& m : made) seen += (seen.empty() ? "" : ", ") + Hex(m.vtable) + " " + std::to_string(m.calls) + "x";
    if (made.empty() || (made.size() > 1 && made[1].calls == made[0].calls))
        throw std::runtime_error("the function at " + Hex(r.base + start) + " naming " + named +
                                 " makes no class at more places than every other (classes made: " + (seen.empty() ? "none" : seen) + ")");
    return {made[0].vtable, "the function at " + Hex(r.base + start) + " naming " + named + " makes " + seen};
}

}  // namespace uht::criterion::gate_recipes
