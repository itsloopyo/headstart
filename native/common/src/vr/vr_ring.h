// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>

// Which of a few pictures is drawn into, which is shown, and which HeadStart's app may still be reading.
// Only the newest one that the graphics card has finished is ever shown: a player who turns their head is
// shown the last picture from where they look now, so nothing is gained by showing an older one first.
namespace uht::vr {

class Ring {
public:
    // One shown, one read, and the others on their way through the graphics card.
    static constexpr int kSlots = 5;

    // The slot to draw the next picture into, or nothing while each is shown, read or on its way.
    // `holds` is the handle the app is reading (ViewReader::Holds). Slots used before come first.
    std::optional<int> Take(std::uint64_t holds) const {
        for (int i = 0; i < kSlots; ++i) {
            const Slot& s = slots_[static_cast<std::size_t>(i)];
            if (i == shown_ || s.ticket || (holds && s.handle == holds)) continue;
            return i;
        }
        return std::nullopt;
    }

    // The picture is drawn as far as the game goes, and the graphics card has it at `ticket`. Each is higher
    // than the last, and none is 0. `handle` is what the app will know the picture by.
    void Drew(int slot, std::uint64_t handle, std::uint64_t ticket) { slots_[static_cast<std::size_t>(slot)] = {handle, ticket}; }

    // The graphics card is through with everything up to `ticket`. Answers the slot to show from now on, or
    // nothing while there is no newer one than the one that is.
    std::optional<int> Finished(std::uint64_t ticket) {
        std::optional<int> newest;
        std::uint64_t best = 0;
        for (int i = 0; i < kSlots; ++i) {
            Slot& s = slots_[static_cast<std::size_t>(i)];
            if (!s.ticket || s.ticket > ticket) continue;
            if (s.ticket > best) {
                best = s.ticket;
                newest = i;
            }
            s.ticket = 0;
        }
        if (newest) shown_ = *newest;
        return newest;
    }

private:
    struct Slot {
        std::uint64_t handle = 0;
        std::uint64_t ticket = 0;  // 0 once the graphics card is through with it
    };
    std::array<Slot, kSlots> slots_{};
    int shown_ = -1;
};

}  // namespace uht::vr
