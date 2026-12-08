// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

#include "discover.h"
#include "fb_math.h"

// The weapon's light turned with the head, LightMultiplier times as far. The renderer's light manager is handed each
// light's transform (discover.h LightSetter); the backend hooks that function, tells the weapon's light by where it
// sits and aims against the game's camera (beam.h), and hands the renderer that light turned. The light the game
// keeps, and everything the game reads from it, stays as the game made it.
namespace uht::frostbite::light {

// `module` is the exe's load address, `size` its image size. The hook goes in at the first view noted once the game
// has made its light manager; when the manager's function in `setter.slot` does not split a handle as discover.h
// says, or the hook cannot go in, the light is left to the game and the log says why.
void Install(std::uintptr_t module, std::size_t size, const found::LightSetter& setter);
bool Installed();

// The game's camera and the camera drawn this frame, from the view the head pose is computed for. Called under the
// view's lock only.
void NoteView(const nd::Camera& clean, const nd::Camera& drawn);

}  // namespace uht::frostbite::light
