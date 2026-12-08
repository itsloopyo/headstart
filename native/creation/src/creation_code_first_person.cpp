// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <array>
#include <cstdint>
#include <set>
#include <tuple>
#include <vector>

namespace uht::creation::code {

namespace {

// mov reg, [rip + global], a global in .data; 0 for anything else.
std::uint32_t GlobalLoad(const Image& img, const Insn& in, int reg) {
    return insn::IsMovRegFromMem(in, reg) && in.IsRipRelative() && img.Data().Contains(in.RipTarget(), 8) ? in.RipTarget() : 0;
}

// The byte global `in` compares with 0 (cmp byte [rip + global], 0); 0 for anything else.
std::uint32_t ByteTest(const Image& img, const Insn& in) {
    const bool cmp = in.map == 0 && in.opcode == 0x80 && (in.reg & 7) == 7 && in.has_imm && in.imm == 0 && in.IsRipRelative();
    return cmp && img.Data().Contains(in.RipTarget(), 1) ? in.RipTarget() : 0;
}

bool IsJe(const Insn& in) { return in.relative && ((in.map == 0 && in.opcode == 0x74) || (in.map == 1 && in.opcode2 == 0x84)); }

// Whether `body` loads three 16-byte rows at `at` of the camera in the global
// `world` and stores a float at `at` of the one in `pass`.
bool CopiesRotation(const Image& img, const Insns& body, std::uint32_t world, std::uint32_t pass, std::int64_t at) {
    std::array<std::uint32_t, 16> holds{};
    std::set<std::int64_t> rows;
    bool stored = false;
    for (const Insn& in : body) {
        if (in.HasMemory() && in.base >= 0 && in.base < 16 && in.index == Insn::kNone) {
            const bool row = in.map == 1 && (in.opcode2 == 0x10 || in.opcode2 == 0x28) && in.rep == 0 && !in.opsize16;
            if (row && holds[in.base] == world) rows.insert(in.disp);
            if (IsFloatStore(in) && holds[in.base] == pass && in.disp == at) stored = true;
        }
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) holds[r] = GlobalLoad(img, in, r);
    }
    return stored && rows.count(at) && rows.count(at + 0x10) && rows.count(at + 0x20);
}

struct Handover {
    std::uint32_t caller, setter, world, pass, sameFrustum;
    std::size_t at;  // the call's index in the caller
    bool operator<(const Handover& o) const {
        return std::tie(caller, setter, world, pass, sameFrustum, at) < std::tie(o.caller, o.setter, o.world, o.pass, o.sameFrustum, o.at);
    }
};

}  // namespace

bool FindFirstPersonPass(const Image& img, const Analysis& an, std::uint64_t frustumAt, std::uint64_t worldAt, FirstPersonPass& out,
                         Fail& fail) {
    // add rdx, frustumAt: 48 83 C2 ib below 0x80, 48 81 C2 id above.
    std::vector<std::uint8_t> add = {0x48, 0x81, 0xC2};
    if (frustumAt < 0x80) add = {0x48, 0x83, 0xC2, static_cast<std::uint8_t>(frustumAt)};
    else
        for (int b = 0; b < 4; ++b) add.push_back(static_cast<std::uint8_t>(frustumAt >> (8 * b)));
    std::set<Handover> found;
    for (const std::uint32_t site : img.Find(img.Text(), add.data(), add.size())) {
        const std::uint32_t fn = an.PrimaryOf(site);
        if (!fn) continue;
        const Insns& body = an.Function(fn);
        const std::size_t i = Analysis::IndexOf(body, site);
        if (i == SIZE_MAX || i < 4 || i + 2 >= body.size()) continue;
        const Insn& call = body[i + 1];
        if (call.opcode != 0xE8 || !call.relative) continue;
        std::uint32_t world = GlobalLoad(img, body[i - 1], kRdx), pass = GlobalLoad(img, body[i - 2], kRcx);
        if (!world || !pass) {
            world = GlobalLoad(img, body[i - 2], kRdx);
            pass = GlobalLoad(img, body[i - 1], kRcx);
        }
        if (!world || !pass || world == pass) continue;
        const std::uint32_t sameFrustum = ByteTest(img, body[i - 4]);
        if (!sameFrustum || !IsJe(body[i - 3]) || body[i - 3].target != body[i + 2].rva) continue;
        found.insert({fn, call.target, world, pass, sameFrustum, i + 1});
    }
    if (found.size() != 1)
        return fail("first-person pass: expected one place that, while a byte global is set, hands a camera global with the frustum at "
                    "+0x%llX of another to a call, found %zu",
                    static_cast<unsigned long long>(frustumAt), found.size());
    const Handover h = *found.begin();
    const Insns& caller = an.Function(h.caller);
    std::set<std::uint32_t> setups;
    for (const auto& call : Calls(caller)) {
        const std::size_t k = call.first;
        if (k >= h.at || caller[k].opcode != 0xE8 || !caller[k].relative) continue;
        const std::uint32_t fn = caller[k].target;
        const Insns& body = an.Body(fn);
        bool hands = false;
        for (const auto& [j, inner] : Calls(body))
            if (body[j].opcode == 0xE8 && body[j].target == h.setter && inner.writer[kRcx] && GlobalLoad(img, *inner.writer[kRcx], kRcx) == h.pass)
                hands = true;
        if (hands && CopiesRotation(img, body, h.world, h.pass, static_cast<std::int64_t>(worldAt))) setups.insert(fn);
    }
    if (setups.size() != 1)
        return fail("first-person pass: expected one function the caller at %s calls first that hands the pass camera (global %s) to the "
                    "frustum setter %s and copies the world camera's (global %s) rotation at +0x%llX to it, found %zu (%s)",
                    Hex(h.caller).c_str(), Hex(h.pass).c_str(), Hex(h.setter).c_str(), Hex(h.world).c_str(),
                    static_cast<unsigned long long>(worldAt), setups.size(), List(setups).c_str());
    out = {*setups.begin(), h.world, h.pass, h.sameFrustum};
    return true;
}

}  // namespace uht::creation::code
