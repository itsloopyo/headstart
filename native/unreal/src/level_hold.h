// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

namespace uht::eyes {

// A level is flat until the player has been in play in it for a moment. The player's controller tells one level from the
// next: it is made new when the engine opens a level, or moved into it, also where the menu and the level are one world.
// What the engine streams in during play leaves it as it is, and holds nothing.
class LevelHold {
public:
    struct Controller {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
        std::uintptr_t level = 0;  // an object made in a dead one's place has another
        bool operator==(const Controller&) const = default;
    };

    // Before each frame that could have two eyes, at `ms`: whether it is flat. The main menu's own controller is not asked about.
    bool Holds(const Controller& now, std::uint64_t ms) {
        if (!Began(now)) return true;
        if (settled_) return false;
        if (!flats_) sinceMs_ = ms;
        // By frames too, as one frame of a level that has just come up can take a second by itself.
        settled_ = flats_ >= kFlats && ms - sinceMs_ >= kFlatMs;
        ++flats_;
        return !settled_;
    }
    // The player is in play with this one.
    void Begin(const Controller& now) {
        if (Began(now)) return;
        began_ = now;
        flats_ = 0;
        settled_ = false;
    }
    bool Began(const Controller& now) const { return now.object && now == began_; }

private:
    // Play can begin a tenth of a second after the level's first picture, which is as soon as High on Life crashes in 3D.
    static constexpr std::uint64_t kFlatMs = 1000;
    static constexpr int kFlats = 30;
    Controller began_;
    std::uint64_t sinceMs_ = 0;
    int flats_ = 0;
    bool settled_ = false;
};

}  // namespace uht::eyes
