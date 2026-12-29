// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_set>
#include <vector>

namespace uht::saber::gs::eyes {

// The engine has the graphics card count how much of each light a view shows, and gives a view shadows from the lights that it
// has a count of. It counts large things such as trees and hills too, and leaves out of a view what it saw nothing of there. A
// light is filed under the place of its view in the list, and a large thing under twice the view's slot, or one more in the
// view's second pass. Both eyes have the player's slot, so what either saw of a tree is filed under view 0.
// The counts are in one table: entries of the light and a count for each of eight views, -1 for none, and after them a bit for
// each entry that is in use.
constexpr std::size_t kViewsOfALight = 8, kLightEntry = sizeof(std::uint64_t) + kViewsOfALight * sizeof(int);

struct LightResult {
    std::uint64_t lightAndView;  // as the engine takes it: the view in the light's low bits
    int count;
};

inline std::vector<LightResult> Filed(const std::uint8_t* table, std::size_t marks) {
    std::vector<LightResult> filed;
    for (std::size_t k = 0; k < marks / kLightEntry; ++k) {
        std::uint32_t bits;
        std::memcpy(&bits, table + marks + k / 32 * sizeof bits, sizeof bits);
        if (!bits) {
            k |= 31;
            continue;
        }
        if (!(bits >> k % 32 & 1)) continue;
        std::uint64_t light;
        int counts[kViewsOfALight];
        std::memcpy(&light, table + k * kLightEntry, sizeof light);
        std::memcpy(counts, table + k * kLightEntry + sizeof light, sizeof counts);
        for (std::size_t view = 0; view < kViewsOfALight; ++view)
            if (counts[view] != -1) filed.push_back({light | view, counts[view]});
    }
    return filed;
}

// What of the table is to outlast the filing of an eye's counts, for which the engine empties it: the other views'. Of the left
// eye's only the right one's is, as the engine files the small views' again with it. That the left eye saw nothing of a tree
// does not outlast the right one's: it would hide the tree from an eye that may see it.
inline std::vector<LightResult> OthersResults(const std::uint8_t* table, std::size_t marks, int eye) {
    std::vector<LightResult> others = Filed(table, marks);
    std::erase_if(others, [eye](const LightResult& r) {
        const std::uint64_t view = r.lightAndView % kViewsOfALight;
        return eye == 0 ? view != 1 : view == 1 || (view == 0 && r.count == 0);
    });
    return others;
}

// Those of them that the eye itself has no count of now.
inline std::vector<LightResult> NotCounted(std::vector<LightResult> others, const std::uint8_t* table, std::size_t marks) {
    std::unordered_set<std::uint64_t> counted;
    for (const LightResult& r : Filed(table, marks)) counted.insert(r.lightAndView);
    std::erase_if(others, [&](const LightResult& r) { return counted.contains(r.lightAndView); });
    return others;
}

}  // namespace uht::saber::gs::eyes
