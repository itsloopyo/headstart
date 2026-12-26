// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_speed_blur.h"

#include <algorithm>
#include <cstring>
#include <ranges>
#include <utility>

namespace uht::ue3 {
namespace {

constexpr std::size_t kStep = 8;  // movss xmm, [reg+disp32] and subss xmm, [disp32]
constexpr std::size_t kLength = 6 * kStep;
constexpr std::size_t kPlaceAt = 4 * sizeof(float);

// Where in the module's data the last place of all is, or 0.
std::uint32_t KeptBy(const std::uint8_t* code) {
    std::array<std::uint32_t, 6> at;
    for (std::size_t i = 0; i < at.size(); ++i) {
        const std::uint8_t* const p = code + i * kStep;
        const bool takes = i >= 3;
        if (p[0] != 0xF3 || p[1] != 0x0F || p[2] != (takes ? 0x5C : 0x10) || (takes ? (p[3] & 0xC7) != 0x05 : (p[3] & 0xC0) != 0x80 || (p[3] & 7) == 4)) return 0;
        std::memcpy(&at[i], p + 4, sizeof at[i]);
        if (i % 3 && at[i] != at[i - 1] + sizeof(float)) return 0;
    }
    return at[3];
}

}  // namespace

std::vector<std::uintptr_t> FindSpeedBlur(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    constexpr std::size_t kChunk = 0x10000;
    std::vector<std::uintptr_t> found;
    std::vector<std::uint8_t> code;
    for (const cameraunlock::memory::Range& r : module.code)
        for (std::uintptr_t at = r.begin; at + kLength <= r.end; at += kChunk) {
            code.resize(std::min<std::uintptr_t>(r.end - at, kChunk + kLength - 1));
            if (!mem.Read(at, code.data(), code.size())) continue;
            for (std::size_t i = 0; i + kLength <= code.size(); ++i) {
                const std::uint32_t last = KeptBy(code.data() + i);
                if (!last) continue;
                const std::uintptr_t kept = last - kPlaceAt;
                const auto holds = [&](const cameraunlock::memory::Range& w) { return w.Contains(kept) && w.Contains(kept + sizeof(SpeedBlur) - 1); };
                if (std::ranges::any_of(module.writable, holds) && std::ranges::find(found, kept) == found.end()) found.push_back(kept);
            }
        }
    return found;
}

void SpeedBlurOfEyes::LeftDone() {
    left_ = *kept_;
    // An eye that was not drawn for a while goes on from the other's, not from where the player was then.
    if (goesOn_) *kept_ = right_;
    inRight_ = true;
}

void SpeedBlurOfEyes::FrameDone() {
    goesOn_ = std::exchange(inRight_, false);
    if (!goesOn_) return;
    right_ = *kept_;
    *kept_ = left_;
}

}  // namespace uht::ue3
