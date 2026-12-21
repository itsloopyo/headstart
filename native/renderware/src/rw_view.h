// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "config.h"
#include "rw_profile.h"
#include "trackers.h"

namespace uht::rw::view {

// What one update of the scene camera draws: the picture on the screen, the
// world into a texture that stands in for the screen ([render]
// world_into_texture), or something of the game's own (a mirror, a shadow).
enum class Pass { Screen, WorldTexture, Other };
constexpr Pass PassOf(bool sceneCamera, bool onScreen, bool worldIntoTexture) {
    if (!sceneCamera) return Pass::Other;
    if (onScreen) return Pass::Screen;
    return worldIntoTexture ? Pass::WorldTexture : Pass::Other;
}

// Takes over the scene camera's begin and end update callbacks (and the
// profile's pose_at function, if it names one). The head pose goes on the
// camera's frame, and on the copies the game keeps of it, before the frame is
// culled and drawn, and comes off when the camera ends its update, so the
// game's update after it reads the clean camera and the aim stays on the
// mouse. `camera` is 0 when the game has none yet; Rebind gives it one. Throws
// when a hook cannot go in.
void Install(uht::view::Trackers& trackers, const Config& config, profile::Profile profile, std::uintptr_t camera);

// The scene camera the hooks act on now; 0 while there is none.
std::uintptr_t Camera();

// Points the hooks at a camera found again (after the game made a new one).
void Rebind(std::uintptr_t camera);

// Lets go of a scene camera the game has freed, so nothing poses it while a new one is awaited.
void Forget();

// Puts back what first person holds of the game's settings (the profile's
// `hold`), for when the scene camera is gone and nothing is drawn. Any thread.
void LetGoHeld();

// Switches first person on or off (the profile has a [first_person]). Any thread.
void FlipFirstPerson();

// True for the update callbacks the backend puts on the scene camera.
bool IsHook(std::uintptr_t address);

}  // namespace uht::rw::view
