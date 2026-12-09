// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "config.h"
#include "dti.h"
#include "image.h"
#include "mtf_math.h"
#include "pose_applier.h"
#include "profile.h"
#include "trackers.h"

// The head pose on what an MT Framework game draws, never on the camera it
// thinks with.
//
// The camera system (sCamera, or the game's class under it) makes each
// viewport's view and projection once a frame from the viewport's uCamera:
// its eye, what it looks at and its up. For the length of that call the
// first viewport's camera holds the head-posed eye, target and up, so the
// view the frame is drawn with carries the head; when it returns the clean
// ones are back, and the aim, the AI and everything else that reads the
// camera find it where the player put it.
//
// With [players] each of the first viewports is a local player's, and its
// camera holds that player's head. Player two's tracker is listened for once
// the second viewport draws a camera that belongs to a player. First person
// and its controls are player one's.
namespace uht::mtf::view {

// Finds the camera system's per-frame function and the uCamera's fields in
// the class registry, and hooks the function. Throws when one is not found.
void Install(const image::Image& img, const dti::Registry& reg, uht::view::Trackers& trackers, const Config& config,
             const profile::Profile& profile, const uht::view::LeanQuery& lean);

// Whether the game says when the sights are up: an [ads] path was resolved.
bool ReadsAim();

// Switches first person on or off (the profile's [first_person]); the camera
// flies between the game's and the eye. From the hotkey thread.
void ToggleFirstPerson();

// A viewport's camera (LastFrame: the first's) as the last camera update left it: the clean
// eye and target the game aims with, and the view the frame was drawn from.
// `serial` counts the updates; `posed` is false when the frame was drawn from
// the camera as the game left it (held with no GameFov, nothing to put on, or
// no camera).
struct Frame {
    std::uint64_t serial = 0;
    bool posed = false;
    V3 cleanEye, cleanTarget;
    V3 eye, target, up;
    // Degrees high, and width over height. The aspect is the last read, posed
    // or not; 0 until one is.
    double fovY = 0, aspect = 0;
    // [players] only. Whether the viewport was drawn from a camera, the player
    // that camera belongs to (0 for none), whether the viewport takes only
    // a part of the window (a split screen's panel), and the viewport's width
    // and height as its region holds them (0 unread). Resident Evil 5's were
    // seen in the units of the screen size its cockpit maps against at
    // 1920x1080 only (the profile's [players]).
    bool drawn = false;
    std::uintptr_t player = 0;
    bool panel = false;
    double panelW = 0, panelH = 0;
};
Frame LastFrame();

// Every player's viewport, LastFrame's first.
std::vector<Frame> LastFrames();

}  // namespace uht::mtf::view
