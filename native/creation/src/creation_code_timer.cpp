// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <set>
#include <utility>
#include <vector>

namespace uht::creation::code {

bool FindTimerFloor(const Image& img, const Analysis& an, const std::string& clampSetting, TimerFloor& out, Fail& fail) {
    std::uint32_t setting = 0;
    if (!SettingObject(img, an, clampSetting, setting, fail)) return false;
    std::set<std::uint32_t> clamps;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(setting + 8)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn) continue;
        const Insns& body = an.Function(fn);
        const std::size_t k = Analysis::IndexOf(body, r.site);
        if (k == SIZE_MAX || !ReadsMemory(body[k])) continue;
        for (std::size_t j = k + 1; j < body.size() && j <= k + 16; ++j) {
            const Insn& in = body[j];
            if (insn::IsCall(in) || insn::IsRet(in)) break;
            if (IsFloatStore(in) && in.IsRipRelative() && img.Data().Contains(in.RipTarget(), 4)) {
                clamps.insert(in.RipTarget());
                break;
            }
        }
    }
    if (clamps.size() != 1)
        return fail("timer: expected the readers of %s to store one float global, the clamp, found %zu (%s)", clampSetting.c_str(),
                    clamps.size(), List(clamps).c_str());
    const std::uint32_t clamp = *clamps.begin();

    // Each update a lea of a timer below the clamp hands to a direct call
    // (Steam next-gen works out the milliseconds in between).
    std::set<std::pair<std::uint32_t, std::uint32_t>> updates;  // update, timer
    for (std::uint32_t timer = clamp >= 0x80 ? clamp - 0x80 : 0; timer <= clamp; ++timer) {
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(timer)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn) continue;
            const Insns& body = an.Function(fn);
            const std::size_t k = Analysis::IndexOf(body, r.site);
            if (k == SIZE_MAX || !insn::IsLea(body[k], kRcx)) continue;
            for (std::size_t j = k + 1; j < body.size() && j <= k + 8; ++j) {
                if (insn::IsCall(body[j])) {
                    updates.emplace(body[j].target, timer);
                    break;
                }
                if (insn::Clobbers(body[j], kRcx)) break;
            }
        }
    }

    struct Hit {
        std::uint32_t update, timer, floorAt, floorMs;
    };
    std::vector<Hit> hits;
    for (const auto& [update, timer] : updates) {
        // The update's code decoded linearly past its branches, to its first ret.
        Insns code;
        for (std::uint32_t at = update; code.size() < 96 && img.Text().Contains(at, 1);) {
            Insn in;
            const std::size_t avail = static_cast<std::size_t>(img.Text().rva) + img.Text().size - at;
            if (!cameraunlock::memory::DecodeX64(img.At(at), avail, at, in)) break;
            code.push_back(in);
            if (insn::IsRet(in)) break;
            at += in.len;
        }
        const std::int64_t clampAt = static_cast<std::int64_t>(clamp) - timer;
        const bool readsClamp = std::any_of(code.begin(), code.end(), [&](const Insn& in) {
            return IsFloatLoad(in) && in.IsMem(kRcx) && in.disp == clampAt;
        });
        if (!readsClamp) continue;
        std::vector<std::size_t> floors;
        for (std::size_t k = 0; k < code.size(); ++k) {
            const Insn& m = code[k];
            if (m.map != 0 || m.opcode < 0xB8 || m.opcode > 0xBF || m.rex_w || m.opsize16 || !m.has_imm || m.imm < 1 || m.imm > 255)
                continue;
            const int reg = (m.opcode & 7) | (m.rex_b ? 8 : 0);
            for (std::size_t j = k + 1; j < code.size(); ++j) {
                const Insn& c = code[j];
                if (insn::IsTwoByte(c, 0x42) && c.has_modrm && c.mod == 3 && c.rm == reg) {
                    floors.push_back(k);
                    break;
                }
                if (insn::Clobbers(c, reg)) break;
            }
        }
        if (floors.size() != 1)
            return fail("timer: the update at %s reads the clamp and holds %zu floors taken by a cmovb, not one", Hex(update).c_str(),
                        floors.size());
        const Insn& m = code[floors.front()];
        hits.push_back({update, timer, m.rva + m.len - 4u, static_cast<std::uint32_t>(m.imm)});
    }
    if (hits.size() != 1) {
        std::set<std::uint32_t> all;
        for (const Hit& h : hits) all.insert(h.update);
        return fail("timer: expected one update handed a timer that reads the clamp at %s back and floors its step, found %zu (%s)",
                    Hex(clamp).c_str(), hits.size(), List(all).c_str());
    }
    out = {hits.front().timer, hits.front().update, hits.front().floorAt, hits.front().floorMs};
    return true;
}

}  // namespace uht::creation::code
