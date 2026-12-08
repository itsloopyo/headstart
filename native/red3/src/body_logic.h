// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "script_code.h"

// What body.cpp decides each frame, apart from the game.
namespace uht::red3::body {

// How fast the body may turn to the view, degrees a second.
constexpr float kTurnDegreesPerSecond = 3600.0f;

// The movement adjustor's requests: the backend's own and everybody else's.
struct Requests {
    unsigned ours = 0, others = 0;
};

// How long the body stays the game's after the last movement adjustment of
// the game's own was seen. The scripts ask for theirs for a tenth to half a
// second at the start of an attack, a dodge or a climb, which goes on longer.
constexpr double kLetGoMs = 1000.0;

// How long ago the scripts' locomotion may have last run for it to count as
// running now.
constexpr double kLocomotionMs = 150.0;

// Whether the body is held on the view this frame: the view is from the eye
// in one of the profile's states, the scripts' own locomotion is what moves
// him (it ran `sinceLocomotionMs` ago), and the game has had no movement
// adjustment of its own for a while (the last was seen `sinceOthersMs` ago).
inline bool Holds(bool eyeDrawnInState, const Requests& requests, double sinceLocomotionMs, double sinceOthersMs) {
    return eyeDrawnInState && requests.others == 0 && sinceLocomotionMs <= kLocomotionMs && sinceOthersMs >= kLetGoMs;
}

// The world heading the animation's movement is locked onto: the one the
// scripts asked the moving agent for while they ask for any speed, else the
// way he faces.
inline float MoveHeading(float askedSpeed, float askedHeading, float facing) { return askedSpeed > 0 ? script::Heading(askedHeading) : facing; }

// The locomotion script reads a move straight behind him as a turn that swings
// from one side to the other (the side flips with each tenth of a degree the
// heading wobbles) and cuts the run to a walk for it
// (CR4LocomotionPlayerControllerScript.CalculateMoveSpeed). Once he moves within this many degrees of
// straight behind the view, the body is turned this far off it to one side,
// kept until he moves a degree further out, so the side the script sees stays
// one.
constexpr float kBehindDegrees = 3.0f;

// The heading the body is turned to: the view's, or just off it on a walk
// back. `side` is the walk back's side, 0 for none, kept between calls.
inline float BodyHeading(float askedSpeed, float askedHeading, float facing, int& side) {
    const float off = script::Heading(static_cast<double>(askedHeading) - facing);
    const float fromBehind = 180.0f - (off < 0 ? -off : off);
    if (askedSpeed <= 0 || fromBehind > kBehindDegrees + (side ? 1.0f : 0.0f)) {
        side = 0;
        return facing;
    }
    if (!side) side = off < 0 ? -1 : 1;
    return script::Heading(static_cast<double>(facing) + side * kBehindDegrees);
}

}  // namespace uht::red3::body
