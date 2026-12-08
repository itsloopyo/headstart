// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// Holding one of the game's bound axes from something other than its own key.
namespace uht::obscure::press {

// An axis as the game's update of its bound axes leaves it each frame.
struct Axis {
    std::uint32_t value = 0;  // 1000 while held
    std::uint32_t pressed = 0, released = 0;  // this frame
    std::uint32_t held = 0;  // milliseconds, 0 when not held
};

// After the game's update: `a` held as well, where `heldBefore` is how long it
// had been held when the update started and `ms` the frame's milliseconds.
// When its key holds it, it is left as the game made it. The game's next
// update sees the held time and makes the press and release itself.
inline void HoldToo(Axis& a, std::uint32_t heldBefore, std::uint32_t ms) {
    if (a.value) return;
    a.pressed = heldBefore == 0;
    a.released = 0;
    a.value = 1000;
    a.held = heldBefore + ms;
}

// The mouse wheel's notches as presses: each held for one frame and let go
// for the next, so every notch is a press of its own. A fast spin queues at
// most kMost.
class Notches {
public:
    static constexpr int kMost = 3;
    void Add(int notches) {
        pending_ += notches < 0 ? -notches : notches;
        if (pending_ > kMost) pending_ = kMost;
    }
    // Whether this frame holds a notch's press.
    bool Step() {
        if (down_) return down_ = false;
        if (!pending_) return false;
        --pending_;
        return down_ = true;
    }
    void Clear() { pending_ = 0, down_ = false; }

private:
    int pending_ = 0;
    bool down_ = false;
};

}  // namespace uht::obscure::press
