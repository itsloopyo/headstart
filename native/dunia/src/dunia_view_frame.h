// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Which build of the player's view works out the frame's head pose.
//
// A frame's views are built from that frame's camera, by several call sites on
// the game and render threads, and the hook keeps each camera it tracked with
// the tracked copy it drew. A build whose camera the history does not hold
// works out a new head pose; a build of a camera the history holds is drawn
// with that copy, whenever it comes. Far Cry 5's cutscenes build the next
// frame's camera 1.5 ms after the last frame's builds, so frames cannot be told
// apart by time: a 2 ms window took that build for a second view of the same
// frame and drew it without the head pose on about half the frames, a 20
// degree jump each time. Every view Far Cry 5 and Far Cry 6 build at the
// player's view's size carries that frame's camera, so a new camera at that
// size is read as a new frame.
//
// A camera that has not moved since the last frame is the history's already:
// the call site that worked out the last pose works it out again once
// kSameFrameMs has passed, so a still camera follows the head once a frame,
// and any call site does once kLeadGoneMs has passed (that site stopped
// building).
namespace uht::dunia::viewframe {

constexpr double kSameFrameMs = 2.0;
constexpr double kLeadGoneMs = 100.0;

// `known`: the camera is in the history. `lead`: this call site worked out the
// last pose. `msSinceComputed`: since that pose.
inline bool ComputesPose(bool known, bool lead, double msSinceComputed) {
    return !known || (lead && msSinceComputed >= kSameFrameMs) || msSinceComputed >= kLeadGoneMs;
}

}  // namespace uht::dunia::viewframe
