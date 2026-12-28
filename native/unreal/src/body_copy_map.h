// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// The bone map of a mesh that takes its pose from another (MasterBoneMap): for
// each of its own bones, the index of the leading mesh's bone it follows. The
// renderer reads a follower's bones, hidden ones included, off the leader by
// that map, so a bone hidden on the follower alone stays drawn. A bone mapped
// to one the leader hides is collapsed on the follower alone, into the place of
// the hidden bone's parent. The renderer takes that place from the follower's
// own bones, in their order, so the parent has to come before the head and have
// skin on it. One without is left out of the pose, and its entry drifts off a
// little every frame (ABZU, 4.12: 0x13c7e69, and the loop at 0x13c8420).
namespace uht::first_person {

// The map of a follower with the leader's own mesh, whose bones answer to
// themselves, with `head` and every bone under it answering to `spare`.
// `parents` holds each bone's parent, before it, and -1 for the root. Empty,
// with `why`, when `spare` cannot stand in: it is the head's, or has bones
// under it, which would be hidden along with it.
inline std::vector<std::int32_t> HeadlessMap(const std::vector<int>& parents, int head, int spare, std::string& why) {
    std::vector<std::int32_t> map(parents.size());
    std::vector<bool> under(parents.size());
    for (std::size_t i = 0; i < parents.size(); ++i) {
        const int parent = parents[i];
        if (parent == spare) {
            why = "the spare bone has bones under it";
            return {};
        }
        under[i] = static_cast<int>(i) == head || (parent >= 0 && under[static_cast<std::size_t>(parent)]);
        map[i] = under[i] ? spare : static_cast<std::int32_t>(i);
    }
    if (under[static_cast<std::size_t>(spare)]) {
        why = "the spare bone is part of the head";
        return {};
    }
    return map;
}

struct BoneMapArray {
    std::uintptr_t data = 0;
    std::int32_t num = 0, max = 0;
};

// How far into the follower at `component`, `size` bytes long, its map's array
// is: the one TArray<int32> of `bones` entries, each its own index. Nothing,
// with `why`, when there is none or more than one.
inline std::optional<std::size_t> FindBoneMap(const ::cameraunlock::memory::Memory& mem, std::uintptr_t component,
                                                 std::size_t size, std::size_t bones, std::string& why) {
    std::vector<std::size_t> found;
    std::vector<std::int32_t> values(bones);
    for (std::size_t at = 0; at + sizeof(BoneMapArray) <= size; at += 8) {
        BoneMapArray array;
        if (!mem.Get(component + at, array) || array.num != static_cast<std::int32_t>(bones) || array.max < array.num ||
            !::cameraunlock::memory::PlausiblePtr(array.data) || !mem.Read(array.data, values.data(), bones * sizeof(std::int32_t)))
            continue;
        bool own = true;
        for (std::size_t i = 0; i < bones && own; ++i) own = values[i] == static_cast<std::int32_t>(i);
        if (own) found.push_back(at);
    }
    if (found.size() == 1) return found[0];
    why = std::to_string(found.size()) + " arrays in the copy map its " + std::to_string(bones) + " bones to themselves";
    return std::nullopt;
}

}  // namespace uht::first_person
