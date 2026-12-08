// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "config.h"
#include "discover.h"
#include "pose_applier.h"
#include "profile.h"
#include "titanium_math.h"
#include "trackers.h"

// The head pose on the cameras Prototype 2's viewport draws and culls from.
//
// Each frame the engine hands the game's camera (and the camera it culls
// from, the same one in play) to the viewport, which copies both into
// cameras of its own that the renderer then draws and culls with
// (found::Handover). The pose goes onto the game's cameras for the length of
// that hand-over and the clean matrices go back as soon as it returns, so the
// viewport's copies follow the head while the game's camera stays where the
// game put it. In the rig (2026-11-12) the hand-over ran once a frame, on the
// thread that owns the game's window, for one viewport and one camera, the
// one the cinematographer keeps and the game's scripts read their camera
// position from.
namespace uht::titanium::view {

struct Setup {
    found::Found found;
};

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

// What the latest hand-over drew from: the game's camera, the frame and lens
// the game gave it and, when the head, first person or GameFov changed them,
// the frame and lens it was drawn with.
struct Drawn {
    std::uintptr_t camera = 0;
    Frame clean, posed;
    Tangents cleanLens, drawnLens;
    bool isPosed = false;
};
Drawn LastDrawn();

// FirstPersonKey: switches the view between the eye and the game's camera,
// flying between them (swoop.h). Any thread.
void ToggleFirstPerson();

}  // namespace uht::titanium::view
