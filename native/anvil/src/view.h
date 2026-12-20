// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cameraunlock/memory/pe_image.h>

#include "config.h"
#include "discover.h"
#include "profile.h"
#include "trackers.h"

// The head pose on the camera AnvilNext publishes to its render views.
//
// The game's publish copies a camera's position, rotation and field of view
// to its stack, calls one virtual function of the camera on the copies, and
// gives the result to every render view (discover.h). One other place in the
// game (ACU.exe 1.5.0 +0x1EFAFE2) calls that function directly and builds a
// view from the result; that path does not go through the vtable, so a view
// made there is drawn without the head pose. When it runs was not found. The backend takes that
// virtual function's place for each camera the manager holds, and puts the
// head pose on the copies after the game's own function has run. The camera
// itself is never written, so what the game aims, moves and steers by stays
// as the game made it.
//
// The game's exe refuses changes to its own code and constants (a patched
// function ends the process within seconds: assassins-creed-unity-headtracking
// .lab/NOTES.md, "VMProtect note"), so nothing in the image is written. A
// camera's pointer to its vtable, in the camera object on the heap, is pointed
// at a copy of that vtable held here, with the one slot changed. Where the
// game's frustum builder has to be reached, it is by a hardware breakpoint,
// which writes no code.
namespace uht::anvil::view {

struct Setup {
    found::Found found;
    // The running image, kept for the life of the game.
    const cameraunlock::memory::pe::Image* image = nullptr;
};

// Starts the thread that takes each camera's virtual function as the manager
// comes to hold it. Also holds the pose off while the game's own menu test
// says a menu is up.
void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup);

}  // namespace uht::anvil::view
