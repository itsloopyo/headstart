// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// The game's own eye tracking turns the player to their gaze as the sights come
// up, sends shots down the gaze and turns the view (Far Cry 5), which takes the
// aim off the crosshair, so none of it runs while head tracking is on. The game
// keeps two bytes side by side: active, then found. When a tracker answers and
// found is clear it sets found, and active to whether the player's options have
// eye tracking on (Far Cry 5 FC_m64.dll 0xe089da2, Far Cry 6 FC_m64d3d12.dll
// 0x29d9847).
namespace uht::dunia::eyetracker {

enum class Change { None, Off, Back };

class Hold {
public:
    // The game sets `active` again when a tracker is found or the options
    // change, so this runs before each camera update, not once.
    Change Update(std::uint8_t* active, bool headTracking) {
        std::uint8_t* found = active + 1;
        if (headTracking) {
            if (!*active) return Change::None;
            *active = 0;
            if (held_) return Change::None;
            held_ = true;
            return Change::Off;
        }
        if (!held_) return Change::None;
        held_ = false;
        if (!*found) return Change::None;
        // The options may have changed since, so the game decides: it finds the
        // tracker again and sets `active` from them.
        *found = 0;
        return Change::Back;
    }

private:
    bool held_ = false;
};

}  // namespace uht::dunia::eyetracker
