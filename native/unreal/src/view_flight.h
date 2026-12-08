// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <optional>
#include <utility>

#include <cameraunlock/unreal/ue_math.h>

#include "first_person_flight.h"

// The [first_person] camera's flight between the game's camera and the eye, a
// frame at a time, with no engine read in it.
namespace uht::view {

namespace cu = ::cameraunlock::unreal;

// One player's camera flight: 0 at the game's camera and 1 at the eye, the
// way it is going, when it went last, and the eye it flies out from and
// whether that eye is at the profile's FOV.
struct Flight {
    enum class Way { None, In, Out } way = Way::None;
    double at = 0;
    double ms = 0;
    first_person::Flown eye{};
    bool eyeOwnFov = false;
};

// The eye a frame is drawn from; `fov` is 0 for the game's.
struct DrawnEye {
    cu::FVector eye{};
    cu::FRotator facing{};
    float fov = 0;
};

// A new frame at `nowMs`: moves `f` on and answers the flight that began this
// frame, if one did. Switching first person on flies the camera from the
// game's to the eye and switching it off flies it back; `wasOff` and
// `wasDrawn` are what the last frame was. `drawn` is the eye this frame is
// drawn from, null when it is not; `eyeNow` is where the eye is this frame
// while it is not drawn, so a flight out leaves from the moving character.
inline Flight::Way StepFlight(Flight& f, double nowMs, const DrawnEye* drawn, double gameFov, bool switchedOff, bool wasOff,
                              bool wasDrawn, const std::optional<std::pair<cu::FVector, cu::FRotator>>& eyeNow) {
    const double step = std::min((nowMs - f.ms) / 1000.0, first_person::kFlightMostAFrame) / first_person::kFlightSeconds;
    f.ms = nowMs;
    Flight::Way began = Flight::Way::None;
    if (drawn) {
        f.eye = {drawn->eye, drawn->facing, drawn->fov > 0 ? drawn->fov : gameFov};
        f.eyeOwnFov = drawn->fov > 0;
        if (wasOff) f.way = began = Flight::Way::In;
        if (f.way != Flight::Way::In) {
            f = {Flight::Way::None, 1.0, nowMs, f.eye, f.eyeOwnFov};
            return began;
        }
        f.at = std::min(f.at + step, 1.0);
        if (f.at >= 1.0) f.way = Flight::Way::None;
    } else {
        if (switchedOff && (wasDrawn || f.way == Flight::Way::In)) f.way = began = Flight::Way::Out;
        if (f.way != Flight::Way::Out) {
            f = {Flight::Way::None, 0.0, nowMs, f.eye, f.eyeOwnFov};
            return began;
        }
        // A car at speed would otherwise leave the camera tens of metres behind.
        if (eyeNow) {
            f.eye.location = eyeNow->first;
            f.eye.rotation = eyeNow->second;
        }
        f.at = std::max(f.at - step, 0.0);
        if (f.at <= 0.0) f.way = Flight::Way::None;
    }
    return began;
}

}  // namespace uht::view
