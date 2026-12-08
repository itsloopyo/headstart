// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include <cameraunlock/memory/memory_view.h>

// The models id Tech 6 places near the eye from its clean view: the HUD and
// the crosshair, world GUI models about 15 cm ahead of the eye, and the arms
// and gun. With the pose only on the renderer's copy of the view they stay
// put under a head turn, but a lean moves the eye past them: a 15 cm lean
// swung DOOM's crosshair and HUD about 400 px across a 1280 px frame
// (b-idtech, 2026-11-07, DOOMx64vk.exe). The model matrix builder is handed
// a copy of each such model with its placement moved by the lean, scaled so
// the crosshair stays on the line to where the shot lands.
namespace uht::idtech::near_models {

// Empty once the builder is hooked; otherwise why it is not. `viewOrigin` is
// renderView_t.vieworg, and `aimText` what the log calls the aim's end.
std::string Install(const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, double cmPerUnit, std::int32_t viewOrigin, const std::string& aimText);

}  // namespace uht::idtech::near_models
