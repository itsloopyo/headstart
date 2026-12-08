// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cull_recipes.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::criterion::cull_recipes {

using namespace scan;

std::uintptr_t RenderViewFunction(const std::vector<Run>& runs, std::string_view slotName) {
    const std::string name(slotName);
    const std::uintptr_t string = StringOnce(runs, slotName);
    // push id (6A id); mov edi, name (BF name); call the registration (E8).
    Pattern registration = {0x6A, -1, 0xBF};
    for (const int b : AddressBytes(string)) registration.push_back(b);
    registration.push_back(0xE8);
    const std::vector<std::uintptr_t> registered = FindAll(runs, registration);
    if (registered.size() != 1)
        throw std::runtime_error("the slot table registers \"" + name + "\" " + std::to_string(registered.size()) + " times, not once");
    const Run* run = RunOf(runs, registered[0], registration.size());
    const std::uint8_t id = run->bytes[registered[0] - run->base + 1];

    // Each fill of the slot: a call into the image with push id at most 12
    // bytes before it (other instructions may sit between) and movaps [eax],
    // xmm0 (0F 29 00) at most 16 bytes after it.
    struct Fill {
        std::uintptr_t at;
        std::uintptr_t callee;
        const Run* run;
    };
    std::vector<Fill> fills;
    for (const Run& r : runs) {
        if (r.writable) continue;
        for (std::size_t i = 12; i + 5 + 16 + 3 <= r.size; ++i) {
            if (r.bytes[i] != 0xE8) continue;
            bool pushed = false;
            for (std::size_t back = 2; back <= 12 && !pushed; ++back) pushed = r.bytes[i - back] == 0x6A && r.bytes[i - back + 1] == id;
            if (!pushed) continue;
            bool stored = false;
            for (std::size_t k = i + 5; k < i + 5 + 16 && !stored; ++k) stored = r.bytes[k] == 0x0F && r.bytes[k + 1] == 0x29 && r.bytes[k + 2] == 0x00;
            if (!stored) continue;
            std::int32_t rel;
            std::memcpy(&rel, r.bytes + i + 1, 4);
            const std::uintptr_t callee = r.base + i + 5 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(rel));
            // The reserve function is code in the same run; an E8 that is a
            // byte of another instruction rarely lands there.
            if (callee < r.base || callee - r.base >= r.size) continue;
            fills.push_back({r.base + i, callee, &r});
        }
    }
    if (fills.empty()) throw std::runtime_error("no code fills the slot \"" + name + "\" (id " + std::to_string(id) + ")");
    for (const Fill& f : fills)
        if (f.callee != fills[0].callee)
            throw std::runtime_error("the fills of the slot \"" + name + "\" call two functions to reserve it (" + Hex(fills[0].callee) + " at " +
                                     Hex(fills[0].at) + ", " + Hex(f.callee) + " at " + Hex(f.at) + ")");

    // The function each fill lies in. A fill that cannot be placed is refused
    // rather than passed over.
    std::vector<std::uintptr_t> found;
    const Pattern copy = {0x8B, 0x45, 0x0C, 0x0F, 0x28, 0x00};
    for (const Fill& f : fills) {
        const Function fn = FramedAround(*f.run, f.at - f.run->base, "the fill of the slot \"" + name + "\"");
        if (fn.pops != 0x1C || !Holds(*f.run, fn.start, fn.end, copy)) continue;
        if (found.empty() || found.back() != f.run->base + fn.start) found.push_back(f.run->base + fn.start);
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " functions that fill the slot \"" + name + "\" return with ret 0x1C and copy their " +
                                 "second argument, not one");
    return found[0];
}

std::uintptr_t FrustumRecordFunction(const std::vector<Run>& runs, std::string_view jobName) {
    const std::string job(jobName);
    const std::uintptr_t named = NamedOnce(runs, jobName);
    const Run& r = *RunOf(runs, named, 4);
    const Function launch = PaddedAround(r, named - r.base, "the code naming the job \"" + job + "\"");

    // The launch loop tests a byte per view, cmp byte [base + index + disp32], 0
    // (80 BC sib disp32 00), and clears it after launching the job for that
    // view, mov byte [base + index + disp32], 0 (C6 84 sib disp32 00).
    std::vector<std::uint32_t> flags;
    for (std::size_t k = launch.start; k + 8 <= launch.end; ++k) {
        if (r.bytes[k] != 0x80 || r.bytes[k + 1] != 0xBC || r.bytes[k + 7] != 0x00) continue;
        const std::uint32_t disp = U32(r, k + 3);
        Pattern clear = {0xC6, 0x84, -1};
        for (const int b : AddressBytes(disp)) clear.push_back(b);
        clear.push_back(0x00);
        if (!Holds(r, launch.start, launch.end, clear)) continue;
        if (std::find(flags.begin(), flags.end(), disp) == flags.end()) flags.push_back(disp);
    }
    if (flags.size() != 1)
        throw std::runtime_error("the function launching \"" + job + "\" at " + Hex(r.base + launch.start) + " tests and clears " +
                                 std::to_string(flags.size()) + " view flags, not one");

    // The one function that sets the flag: mov byte [base + index + disp32], r8
    // (88, a ModRM of 84 + reg * 8, sib, disp32).
    struct Store {
        const Run* run;
        std::size_t at;
    };
    std::vector<Store> sets;
    for (const Run& s : runs) {
        if (s.writable) continue;
        for (std::size_t k = 0; k + 7 <= s.size; ++k)
            if (s.bytes[k] == 0x88 && (s.bytes[k + 1] & 0xC7) == 0x84 && U32(s, k + 3) == flags[0]) sets.push_back({&s, k});
    }
    if (sets.size() != 1)
        throw std::runtime_error(std::to_string(sets.size()) + " stores set the view flag (+" + Hex(flags[0]) + ") \"" + job + "\" tests, not one");

    const Store& set = sets[0];
    const Function record = FramedAround(*set.run, set.at, "the store that sets the view flag of \"" + job + "\"");
    const std::uintptr_t start = set.run->base + record.start;
    // The hook calls it as the game does: the matrix in EDI, the planes in
    // ECX, three stack arguments popped by ret 12.
    if (record.pops != 12)
        throw std::runtime_error("the function at " + Hex(start) + " that sets the view flag of \"" + job + "\" pops " +
                                 std::to_string(record.pops) + " bytes of arguments, not 12");
    if (!Holds(*set.run, record.start, set.at, {0x0F, 0x28, 0x07}) || !Holds(*set.run, record.start, set.at, {0x0F, 0x28, 0x01}))
        throw std::runtime_error("the function at " + Hex(start) + " that sets the view flag of \"" + job +
                                 "\" does not read a matrix through EDI and planes through ECX (movaps xmm0, [edi] and [ecx])");
    return start;
}

}  // namespace uht::criterion::cull_recipes
