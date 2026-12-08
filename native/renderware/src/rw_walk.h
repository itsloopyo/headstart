// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include "rw_first_person.h"
#include "rw_profile.h"

// First person's walk (the profile's [first_person] walk): while the eye is
// where the view is going, the player's body is kept facing the view and the
// game's own movement code carries him the way the keys push, so back walks
// him backwards and left and right step him sideways.
namespace uht::rw::walk {

struct Step {
    float x, y;
};

// The ped's movement for this frame (`x` to its right, `y` ahead, as the
// animation gave it for a body facing `body`), turned so a body that stays
// facing `body` moves as one facing `keys` would. Headings in radians as the
// game keeps a ped's: 0 faces +y, growing toward -x.
inline Step Turned(float body, float keys, float x, float y) {
    const float turn = keys - body;
    const float c = std::cos(turn), s = std::sin(turn);
    return {x * c - y * s, x * s + y * c};
}

// The ped's heading, the heading it turns to, and its movement this frame.
struct Ped {
    float heading, goal, x, y;
};

// One player's walk, frame by frame.
class Steering {
public:
    // The control function has run and left `goal` as the heading to turn to.
    void Controlled(float goal) { controlGoal_ = goal; }

    // Before the velocity function: the ped faces `view` and its movement goes
    // the way the keys push, which is the goal while they are `pushed` and
    // the same angle from the view as it last was while he slows down after.
    // False, with the ped left alone, when something after the control
    // function wrote another goal (a fight's target, a gun's aim).
    bool Steer(Ped& ped, float view, bool pushed) {
        if (ped.goal != controlGoal_) {
            Rest();
            return false;
        }
        if (pushed) fromView_ = ped.goal - view;
        const Step step = Turned(ped.heading, view + fromView_, ped.x, ped.y);
        ped = {view, view, step.x, step.y};
        return true;
    }

    // A frame that was not steered: the keys' last angle is forgotten.
    void Rest() { fromView_ = 0; }

private:
    float controlGoal_ = 0;
    float fromView_ = 0;
};

// Hooks the profile's two functions. Throws when a hook cannot go in.
void Install(const profile::Walk& walk, const first_person::Switch& fp);

}  // namespace uht::rw::walk
