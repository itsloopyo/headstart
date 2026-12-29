// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <vector>

#include "cry_discovery.h"
#include "cry_profile.h"

// The profile's [[cvar]] holds, set through the engine console: IConsole::GetCVar,
// ICVar::Set(float) (an integer variable truncates it) and, to read back,
// ICVar::GetFVal, at the slots discovery read off the game (cry_discovery.cpp
// FindConsole). Run on the thread that runs ISystem::Render.
namespace uht::crycvars {

// `console` is discovery's; empty when it was not found.
void Install(const std::optional<cry::Console>& console, const std::vector<cry::profile::CVarHold>& holds);

// Once a frame. `tracking` is whether head tracking is on; `placed` whether
// the camera is in a level. A hold is set while tracking is on and given the
// game's value back when it goes off; a `once` hold is set the first frame the
// camera is placed and then left to the game. `fovScale` is tan(fov / 2) of the
// last frame drawn over the game's own (GameFov; 1 at the game's own), which a
// `fov` hold draws the FOV it follows at, and is held while that is not 1
// whether tracking is on or not. A hold with `eyes` goes by `eyes`, what the
// game is drawn for now, and not by tracking.
void Update(bool tracking, bool placed, double fovScale, cry::profile::Eyes eyes);

}  // namespace uht::crycvars
