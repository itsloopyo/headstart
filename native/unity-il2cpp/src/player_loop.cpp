// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player_loop.h"

#include <algorithm>
#include <cstddef>

namespace uht::unity {

std::string InsertAfter(std::vector<LoopSystem>& loop, const void* type, LoopSystem ours) {
    const auto size = static_cast<std::ptrdiff_t>(loop.size());
    if (loop.empty() || loop[0].under != size - 1) return "the player loop's first system does not hold all the others";
    for (std::ptrdiff_t i = 0; i < size; ++i)
        if (loop[i].under < 0 || i + loop[i].under >= size) return "a system of the player loop holds more than there are";
    const auto found = std::find_if(loop.begin(), loop.end(), [type](const LoopSystem& s) { return s.type == type; });
    if (found == loop.end()) return "the player loop has no such system";
    const std::ptrdiff_t after = found - loop.begin();
    // The root itself has no place after it.
    if (after == 0) return "the system is the whole player loop";
    for (std::ptrdiff_t i = 0; i < after; ++i)
        if (i + loop[i].under >= after) ++loop[i].under;
    ours.under = 0;
    loop.insert(loop.begin() + after + loop[after].under + 1, ours);
    return {};
}

}  // namespace uht::unity
