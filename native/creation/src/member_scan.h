// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include "creation_discovery.h"

// [head] where the layout has no loaded 3D (Starfield): the PlayerCharacter
// member holding the one node the bone is found below.
namespace uht::creation::head {

struct MemberScan {
    std::uint64_t member = 0;                                    // 0 unless exactly one bone was found
    std::vector<std::pair<std::uintptr_t, std::uint64_t>> bones;  // each bone, and the first member it was found below
    int visited = 0;                                              // nodes read in all
};

// Each pointer in the first `bytes` of `player` that `isNode` takes is looked
// below once with `search(node, budget, visited)`, which returns the bone or
// 0 and adds the nodes it reads to `visited`, reading no more than `budget`.
// The scan stops once `maxNodes` nodes are read. Two bones of the name (a
// first-person and a third-person skeleton) cannot be told apart, so none is
// taken.
template <class IsNode, class Search>
MemberScan ScanMembers(const cameraunlock::memory::Memory& mem, std::uintptr_t player, std::uint64_t bytes, int maxNodes, IsNode&& isNode, Search&& search) {
    MemberScan scan;
    std::vector<std::uintptr_t> looked;
    for (std::uint64_t at = 0; at < bytes && scan.visited < maxNodes; at += 8) {
        const std::uintptr_t p = mem.Ptr(player + at);
        if (!cameraunlock::memory::PlausiblePtr(p) || std::find(looked.begin(), looked.end(), p) != looked.end() || !isNode(p)) continue;
        looked.push_back(p);
        const std::uintptr_t bone = search(p, maxNodes - scan.visited, scan.visited);
        if (bone && std::none_of(scan.bones.begin(), scan.bones.end(), [&](const auto& b) { return b.first == bone; }))
            scan.bones.emplace_back(bone, at);
    }
    if (scan.bones.size() == 1) scan.member = scan.bones.front().second;
    return scan;
}

}  // namespace uht::creation::head
