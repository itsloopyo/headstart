// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

// Which of Trailmakers' own cameras is put on, by what the game has on and what
// the player asked for: no game calls, so tests can run it. The game keeps one
// first-person switch on foot and a list of cameras to pick from in a seat. With
// first person off, whatever the player picks with the game's own camera key
// stands; leaving first person with that key switches it off.
namespace uht::unity::trailmakers {

struct Native {
    // The character on foot, or the seat it sits in; null while there is neither.
    const void* place = nullptr;
    bool seated = false;
    // The game's own first-person camera is the one picked.
    bool on = false;
    // The seat's camera picked, and whether the player picked it with the game's key since the last step.
    int index = -1;
    bool playerPicked = false;
    // The game allows no camera change in the seat (a challenge that forces one, a camera block in use).
    bool locked = false;
};

struct Act {
    // The game's first-person camera to put on (true, again in a seat just taken, whose own
    // fade in it cuts short) or take off.
    std::optional<bool> set;
    // With `set` false in a seat: the camera to go back to, or -1 for one never seen.
    int index = -1;
    // The player left first person with the game's own key.
    bool left = false;
};

class Switch {
public:
    Act Step(const Native& n, bool on, bool held) {
        Act act;
        if (!n.place) {
            place_ = nullptr;
            return act;
        }
        const bool same = n.place == place_;
        place_ = n.place;
        const bool locked = n.seated && n.locked;
        bool& ours = n.seated ? oursSeat_ : oursFoot_;
        if (!n.on) ours = false;
        if (on && !n.on && same && last_ && (!n.seated || n.playerPicked)) {
            on = false;
            act.left = true;
        }
        const bool want = on && !held;
        const bool switchedOff = wasOn_ && !on;
        wasOn_ = on;
        last_ = n.on;
        if (locked) return act;
        if (want && !n.on) {
            if (n.seated) other_ = n.index;
            ours = true;
            act.set = last_ = true;
        } else if (want && n.seated && !same) {
            act.set = true;
        } else if (!want && n.on && (ours || switchedOff)) {
            if (n.seated) act.index = other_;
            ours = false;
            act.set = last_ = false;
        }
        return act;
    }

    // The seat camera the player had where first person was put on over it, else -1.
    int PlayersCamera() const { return oursSeat_ ? other_ : -1; }
    // The on-foot camera is on by first person, not by the player's own pick.
    bool FootIsOurs() const { return oursFoot_; }
    // The player's seat camera was put back as the seat was left.
    void LeftSeat() { oursSeat_ = false; }

private:
    const void* place_ = nullptr;
    // The game's switch here as the last step left it, and whether first person was on.
    bool last_ = false;
    bool wasOn_ = false;
    // First person was put on here, not by the player's own pick.
    bool oursFoot_ = false;
    bool oursSeat_ = false;
    int other_ = -1;
};

}  // namespace uht::unity::trailmakers
