// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

#include "discover.h"
#include "fb_math.h"

// The weapon's light turned with the head, LightMultiplier times as far. The renderer's light manager is handed each
// light's transform (discover.h LightSetter), and a light made with a parent takes its place from that parent's
// transform instead (discover.h LightStore), as Dead Space's flashlight beam does. The backend hooks the functions both
// go through, tells the weapon's light by where it sits and aims against the game's camera (beam.h), and hands the
// renderer that light, or what it hangs from, turned. Everything the game reads of its own stays as the game made it.
namespace uht::frostbite::light {

// `module` is the exe's load address, `size` its image size. The hooks go in at the first view noted once the game
// has made its light manager; when the code behind it does not read as discover.h says, or a hook cannot go in, the
// lights are left to the game and the log says why. A light made before then with a parent is not followed; Dead Space
// makes its flashlight beam each time the gun is raised.
void Install(std::uintptr_t module, std::size_t size, const found::LightSetter& setter);
bool Installed();

// The game's camera and the camera drawn this frame, from the view the head pose is computed for. Called under the
// view's lock only.
void NoteView(const nd::Camera& clean, const nd::Camera& drawn);

}  // namespace uht::frostbite::light
