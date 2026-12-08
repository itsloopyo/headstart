// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_set>
#include <vector>

namespace uht::view {

// The GetPlayerViewPoint implementations seen so far, each with the detour it
// was given. One seen for the first time is handed out once, and an address is
// never given a second detour.
class ViewPointWatch {
public:
    struct Target {
        std::uintptr_t address = 0;
        // The detour it goes through; none past the last detour there is.
        std::optional<std::size_t> detour;
    };

    explicit ViewPointWatch(std::size_t detours) : detours_(detours) {}

    // The implementations in `found` not seen before, in address order, each
    // given the next free detour.
    std::vector<Target> Take(const std::unordered_set<std::uintptr_t>& found) {
        std::vector<std::uintptr_t> fresh;
        for (const std::uintptr_t address : found)
            if (seen_.insert(address).second) fresh.push_back(address);
        std::sort(fresh.begin(), fresh.end());
        std::vector<Target> out;
        for (const std::uintptr_t address : fresh) {
            Target t{address, std::nullopt};
            if (given_ < detours_) t.detour = given_++;
            out.push_back(t);
        }
        return out;
    }

private:
    std::size_t detours_;
    std::size_t given_ = 0;
    std::unordered_set<std::uintptr_t> seen_;
};

}  // namespace uht::view
