// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "native_read.h"

// Single player only (owner ruling of 2026-11-02): the backend never touches an
// online session. Guard::Online() asks the profile's [online] natives; Watch()
// asks them four times a second for as long as the game runs and, the first
// time any reads true, hands the reason to the backend's trip, which takes the
// hooks out. The DLL stays mapped: a script or render thread can still be
// inside a detour's code when the hooks come out, and unmapping it there would
// crash. A dev build plays isolated input from a thread of its own that cannot
// be stopped, so there the watch ends the game instead of tripping: a test
// game never goes online with the backend in it.
namespace uht::rage::online {

struct Guard {
    std::vector<std::pair<std::string, std::uintptr_t>> natives;
    NativeReader read = nullptr;

    // The first native that reads true, or an empty string.
    std::string Online() const;
};

// Runs on the watch's thread once, with the native that read true (release builds).
using Trip = void (*)(const std::string& why);

// Starts the watch on a thread of its own; returns at once.
void Watch(Guard guard, Trip trip);

// True from the moment the watch has seen a session, before its trip runs.
bool Tripped();

}  // namespace uht::rage::online
