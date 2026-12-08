// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <chrono>
#include <map>
#include <string>

#include "pose_applier.h"
#include "profile.h"
#include "script_state.h"
#include "view_discovery.h"

// The head pose in an Asura frame. The view's rotation setter is detoured to
// see the view published; Present (through the aim marker's overlay) ends
// the frame. From the two stacks the frame split (frame_split.h) names the
// update and the render, and each gets an entry hook: the render's puts the
// pose into the main view (its position written, its rotation set through the
// setter so the angles and the frustum follow), and the update's and Present
// put the view the game published back, so only the render reads it posed. A
// game state whose render has no hook yet (a menu, then a level) is split
// again the first frame it publishes and presents. Where the code must stay as
// it is, the hooks are breakpoints, and the update's and the render's move to
// the newest split.
namespace uht::asura::frame_hook {

struct Setup {
    const Image* image = nullptr;
    view::ViewFound view;
    profile::Profile profile;
    // Every path the profile names, by its text.
    std::map<std::string, state::Source> paths;
    // Aliens vs. Predator's code is left unchanged: the setter, the update and
    // the render get debug-register breakpoints (core's hw_breakpoint.h) instead of
    // inline hooks.
    bool codeStays = false;
};

// Hooks the setter (a detour, or a breakpoint when the code stays) and starts
// watching Presents. MinHook must be initialised.
void Install(Setup setup, uht::view::Session& session);

// Waits for the overlay that watches Present to go in, and throws if it did not,
// since without it the view is never posed. Then waits up to `within` for the
// first Present, and says so when none came (Aliens vs. Predator presents
// nothing while minimised); the view is posed from the first one that does.
void WaitForPresent(std::chrono::seconds within);

}  // namespace uht::asura::frame_hook
