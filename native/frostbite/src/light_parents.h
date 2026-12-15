// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

// Which transforms lights hang from, by handle, with no game in it. Has is asked for every transform the game sets, from
// any thread, so it takes no lock. Two handles a multiple of 65536 apart share a place, and the later one noted has it.
namespace uht::frostbite {

class LightParents {
public:
    // `transform` was given out as a new transform's handle: whatever had the handle before is gone.
    void Made(std::uint32_t transform) {
        std::lock_guard<std::mutex> hold(lock_);
        Child& c = children_[Place(transform)];
        if (c.light) Leave(c.parent);
        c = {transform, 0, false};
        Parent& p = parents_[Place(transform)];
        if (p.transform == transform) {
            p.transform = 0;
            p.lights = 0;
        }
    }

    // The game hung `child` from `parent`, 0 for none, in place of what it hung from. It may do so before or after the
    // light whose transform `child` is has been made.
    void Hung(std::uint32_t child, std::uint32_t parent) {
        std::lock_guard<std::mutex> hold(lock_);
        Child& c = Own(child);
        if (c.light) {
            Leave(c.parent);
            Join(parent);
        }
        c.parent = parent;
    }

    // A light was made whose transform is `transform`.
    void LightMade(std::uint32_t transform) {
        if (!transform) return;
        std::lock_guard<std::mutex> hold(lock_);
        Child& c = Own(transform);
        if (!c.light) Join(c.parent);
        c.light = true;
    }

    // Whether a light hangs from `transform`.
    bool Has(std::uint32_t transform) const {
        return transform != 0 && parents_[Place(transform)].transform.load(std::memory_order_relaxed) == transform;
    }

private:
    struct Child {
        std::uint32_t transform = 0;
        std::uint32_t parent = 0;
        bool light = false;
    };
    struct Parent {
        std::atomic<std::uint32_t> transform{0};
        std::uint32_t lights = 0;
    };

    static constexpr std::size_t kPlaces = 1u << 16;
    static std::size_t Place(std::uint32_t transform) { return transform & (kPlaces - 1); }

    Child& Own(std::uint32_t transform) {
        Child& c = children_[Place(transform)];
        if (c.transform != transform) {
            if (c.light) Leave(c.parent);
            c = {transform, 0, false};
        }
        return c;
    }
    void Join(std::uint32_t parent) {
        if (!parent) return;
        Parent& p = parents_[Place(parent)];
        if (p.transform != parent) p.lights = 0;
        p.transform = parent;
        ++p.lights;
    }
    void Leave(std::uint32_t parent) {
        Parent& p = parents_[Place(parent)];
        if (parent && p.transform == parent && --p.lights == 0) p.transform = 0;
    }

    std::mutex lock_;
    std::array<Child, kPlaces> children_{};
    std::array<Parent, kPlaces> parents_{};
};

}  // namespace uht::frostbite
