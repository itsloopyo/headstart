// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "follow.h"

// [vr] hands: the player's own hands and what they hold, where the game draws them small and near. On a screen nobody
// sees that. Two eyes do: Ghostrunner's sword has a guard of 3 cm, 14 cm from the eyes. While the eyes' frame is drawn
// they are made some number of times as large about the eye, and as much further off, so they cover the same of the view.
namespace uht::hands {

namespace cu = ::cameraunlock::unreal;

inline cu::FVector Grown(const cu::FVector& eye, const cu::FVector& at, double by) {
    return {eye.X + (at.X - eye.X) * by, eye.Y + (at.Y - eye.Y) * by, eye.Z + (at.Z - eye.Z) * by};
}

// The game's own place of a component that reads `now` before it is grown, with `own` and `left` from the last time: its
// place then, and what it read once that was put back. The engine rounds what it is given, and to take the rounded place
// for the game's each time would move the hands a little every frame.
inline const follow::Relative& OwnPlace(const follow::Relative& now, const follow::Relative& own, const follow::Relative& left) {
    const auto equal = [](const cu::FVector& a, const cu::FVector& b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z; };
    const bool same = equal(now.location, left.location) && equal(now.scale, left.scale) && now.rotation.Pitch == left.rotation.Pitch &&
                      now.rotation.Yaw == left.rotation.Yaw && now.rotation.Roll == left.rotation.Roll;
    return same ? own : now;
}

// Those of `components` that hang from no other of them: one that does is already grown with it.
template <class ParentOf>
std::vector<std::uintptr_t> Topmost(const std::vector<std::uintptr_t>& components, ParentOf&& parentOf) {
    constexpr int kDeep = 32;
    std::vector<std::uintptr_t> top;
    for (const std::uintptr_t c : components) {
        bool under = c == 0;
        for (const std::uintptr_t before : top) under = under || before == c;
        std::uintptr_t by = under ? 0 : parentOf(c);
        for (int i = 0; by && !under && i < kDeep; ++i, by = parentOf(by))
            for (const std::uintptr_t other : components) under = under || other == by;
        if (!under) top.push_back(c);
    }
    return top;
}

// The first of `component` and all that hangs from it that `collides`, or 0.
template <class ChildrenOf, class Collides>
std::uintptr_t Colliding(std::uintptr_t component, ChildrenOf&& childrenOf, Collides&& collides, int deep = 0) {
    constexpr int kDeep = 32;
    if (collides(component)) return component;
    if (deep == kDeep) return 0;
    for (const std::uintptr_t child : childrenOf(component))
        if (const std::uintptr_t found = child ? Colliding(child, childrenOf, collides, deep + 1) : 0) return found;
    return 0;
}

// Which parts have been found to collide. One that has stays refused, as a sword's hit box may be there for the swing
// alone, and with it all of them, or the hands and the sword they hold would come apart.
class Refused {
public:
    template <class IndexOf, class Hits>
    bool Any(const std::vector<std::uintptr_t>& parts, IndexOf&& indexOf, Hits&& hits) {
        bool any = false;
        for (const std::uintptr_t part : parts) {
            const auto known = parts_.find(part);
            if (known != parts_.end() && known->second == indexOf(part)) any = true;
            else if (hits(part)) {
                parts_[part] = indexOf(part);
                any = true;
            }
        }
        return any;
    }

private:
    std::unordered_map<std::uintptr_t, std::int32_t> parts_;  // by its object's index
};

class Grower : follow::Places {
public:
    // Throws when the build lacks a SceneComponent function or field it needs.
    Grower(const ue::Discovery& discovery, const cu::Reflection& refl);

    // Game thread, in the frame's draw, after all that reads where the game has them. When one
    // collides with anything, or carries what does, all stay as they are: it would hit what the game's own does not reach.
    void Grow(const std::vector<std::uintptr_t>& components, const cu::FVector& eye, double by);
    // Game thread, once the frame is drawn: each has the game's own place and size again.
    void PutBack();

private:
    struct Kept {
        std::int32_t index = -1;  // the object's, so a new component at the address is told apart
        follow::Relative own, left;
        bool grown = false;
    };
    std::vector<std::uintptr_t> ChildrenOf(std::uintptr_t component) const;
    bool Collides(std::uintptr_t component) const;

    const cu::Reflection& refl_;
    cu::ScriptFunction collision_;
    std::uintptr_t primitive_ = 0;
    std::int32_t attachParent_ = 0, attachChildren_ = 0;
    Refused refused_;
    std::unordered_map<std::uintptr_t, Kept> kept_;
};

}  // namespace uht::hands
