// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include <cameraunlock/logging/file_log.h>

#include "steady_clock.h"
#include "swoop.h"
#include "view_types.h"

// A first-person view drawn from the eye a backend reads off the player's head
// bone, in the shared frame: the swoop between it and the game's camera, why the
// view is on the game's camera when it is, and the log lines for each change.
// The backend works out, each frame, which view the frame wants (flight::Flight
// View) and where the eye is; this does the rest the same way in every engine.
namespace uht::eye {

// Further from the head bone than this, the game's camera is not the one that
// follows the player (a cutscene's, a death's, a vehicle chase camera's far
// pull), and first person hands the view back to it. Over-the-shoulder cameras
// sit between about 1 and 2 m from the head (Dead Space run f1, 2026-11-24:
// 1.0 to 1.9 m standing, walking and looking down).
inline constexpr double kPlayersCameraM = 3.0;

class EyeView {
public:
    using View = flight::Flight::View;

    // Says once, when it changes, why the frame is drawn from the game's
    // camera; nullptr when it is not.
    void Why(const char* why) {
        if (why ? why_ == why : why_.empty()) return;
        why_ = why ? why : "";
        if (why) ::cameraunlock::logging::Line("first person shows the game's camera: %s", why);
    }

    // Like Why, for a reason whose text carries a number that changes every
    // frame: said once until a different reason comes between.
    void WhyOnce(const char* kind, const char* why) {
        if (why_.rfind(kind, 0) == 0) return;
        Why(why);
    }

    // Steps the swoop and moves `location` and `rotation` (the game's camera
    // this frame) to where the frame is drawn from: the eye, looking where the
    // game's camera looks, or the camera flying between the two. `eye` is read
    // only when `view` is Drawn; `fov` is the game's, which both ends keep.
    // True when the frame is not drawn from the game's camera.
    bool Step(double nowMs, View view, const Vec3& eye, double fov, Vec3& location, Rot& rotation) {
        namespace log = ::cameraunlock::logging;
        const auto was = flight_.Going();
        flight::Flown flown;
        const bool flying = flight_.Step(nowMs, view, {location, rotation, fov}, {eye, rotation, fov}, flown);
        if (flight_.Going() != was && flight_.Going() != flight::Flight::Way::None)
            log::Line(flight_.Going() == flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                 : "first person: the camera flies out to the game's");
        const bool drawn = !flying && view == View::Drawn;
        if (flying) {
            location = flown.location;
            rotation = flown.rotation;
        } else if (drawn) {
            location = eye;
        }
        if (drawn != fromEye_ && !flying) {
            fromEye_ = drawn;
            log::Line(drawn ? "first person: the view is at the player's eye" : "first person: the game's own view");
        }
        return flying || drawn;
    }

    // Whether the last frame was drawn from the eye, not flying.
    bool FromEye() const { return fromEye_; }
    const flight::Flight& Flight() const { return flight_; }

private:
    flight::Flight flight_;
    std::string why_ = "none yet";
    bool fromEye_ = false;
};

}  // namespace uht::eye
