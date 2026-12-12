// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <string>
#include <vector>

#include "profile_shared.h"

// An L.A. Noire profile. The backend finds the camera, the frame clock, the
// reticle, the camera sweep and the post-processing chain in the game's code by
// their bytes, so a profile names no path: it gives the camera modes the
// player drives, the lean's standoff, the frame rate's default and the
// strength of the backend's own picture passes.
namespace uht::bondi::profile {

// [cameras]: the game's camera modes by their RTTI class names.
struct Cameras {
    // The modes the player drives. In any other (cutscenes, scripted shots,
    // the main menu, a mode not listed) the pose is held off.
    std::vector<std::string> player;
    // The walking mode, whose field of view is the game's un-zoomed one.
    std::string walking;
};

// [frame_rate]: the game steps in fixed 2 / 59.94 s frames, which the backend
// replaces with the frame's real time.
struct FrameRate {
    bool present = false;
    // The most frames per second the unlock runs at; the display's refresh
    // rate is used below it.
    int max = 0;
};

// [post]: the backend's own passes over the scene, before the game's bloom,
// depth of field and HUD. 0 turns a pass off.
struct Post {
    bool present = false;
    double ambientOcclusion = 0;
    double sharpening = 0;
    double vibrance = 0;
    double contrast = 0;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    uht::profile::ReticleShared reticle;
    Cameras cameras;
    FrameRate frameRate;
    Post post;
    // [screen_fit] enabled: the picture is fitted to a monitor of another shape.
    bool screenFit = false;
    // [display_modes] enabled: the game's display options list every monitor's shape.
    bool displayModes = false;
    // [absent] <feature> = "<what the game does not have>" (kAbsent in profile.cpp).
    std::map<std::string, std::string> absent;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when there is none: the backend runs only in a game a
// profile names.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::bondi::profile
