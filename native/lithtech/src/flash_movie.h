// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "frame.h"
#include "image.h"

// F.E.A.R. 2's Scaleform HUD movie. The game code hands the movie each frame
// to a small function of its own that reads one ActionScript global off it (the
// profile's [flash] names the global); that function is found by its shape
// around the global's name and detoured. There, on the game thread, the values
// the profile's gates read are taken off the movie, and the crosshair clip is
// moved onto where the clean aim lands in the turned frame, through the
// movie's own GetVariable and SetVariable.
namespace uht::lithtech::flash {

// Finds the reader of `movieGlobal` in the game modules and detours it. `clip`
// is the crosshair's clip, if it is to be moved; `watched` are the values read
// each frame for Value. Throws when no function of that shape, or more than
// one, reads the global.
void Install(const std::vector<Module>& gameModules, const std::string& movieGlobal, const std::optional<std::string>& clip,
             const std::vector<std::string>& watched);

// A watched value as the movie last gave it: a number, or a boolean as 1 or 0;
// nothing before the movie is first seen or when the value is neither.
std::optional<double> Value(const std::string& path);

// Where the crosshair belongs, as a fraction of the frame drawn (x rightward,
// y downward, the centre at 0.5, 0.5). Game thread.
void Aim(const ScreenPoint& at);
// Puts the clip back where the game keeps it. Game thread.
void Release();

// The drawn picture's width over height, from the world scene's fields of view, for
// every frame drawn, posed or not. Any thread.
void NotePicture(double shape);

}  // namespace uht::lithtech::flash
