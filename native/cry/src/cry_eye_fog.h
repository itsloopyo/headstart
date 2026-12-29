// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

// The colour that the fog gives a particle or something see-through. The engine keeps those in a list of each view's and writes a
// thing's place in it on the thing, which both eyes share. So the left eye could go by a place in the right eye's list, and read past
// the end of its own. A place in this list is good in any view.
namespace uht::cry::eyes {

using Fog = std::array<float, 4>;
inline constexpr Fog kNoFog{0, 0, 0, 1};  // as the engine has it for place 0

class FogList {
public:
    // The places of a frame outlive it by three: the renderer is a frame behind.
    static constexpr std::uint32_t kFrames = 4, kMost = 0x2000;
    static constexpr std::uint16_t kOurs = 0x8000;

    static bool Has(std::uint16_t place) { return (place & kOurs) != 0; }

    // On the main thread, before anything of a frame is added. Whether the last frame had more than there is room for.
    bool Next() {
        const std::uint32_t last = frame_.load(std::memory_order_relaxed), next = (last + 1) % kFrames;
        const bool full = count_[last].load(std::memory_order_relaxed) > kMost;
        count_[next].store(0, std::memory_order_relaxed);
        frame_.store(next, std::memory_order_release);
        return full;
    }

    // On any thread. 0, which is no fog, once the frame is full.
    std::uint16_t Add(const float fog[4]) {
        const std::uint32_t frame = frame_.load(std::memory_order_acquire), at = count_[frame].fetch_add(1, std::memory_order_relaxed);
        if (at >= kMost) return 0;
        (*list_)[frame * kMost + at] = {fog[0], fog[1], fog[2], fog[3]};
        return static_cast<std::uint16_t>(kOurs | frame * kMost | at);
    }

    const Fog& At(std::uint16_t place) const { return (*list_)[place & ~kOurs]; }

private:
    std::atomic<std::uint32_t> frame_{0};
    std::array<std::atomic<std::uint32_t>, kFrames> count_{};
    std::unique_ptr<std::array<Fog, kFrames * kMost>> list_ = std::make_unique<std::array<Fog, kFrames * kMost>>();
};

// Whether a view that was given `count` of them has the engine's own `place`, which begins at 1.
inline bool InList(std::uint16_t place, std::uint32_t count) { return place != 0 && place <= count; }

}  // namespace uht::cry::eyes
