// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "combine/discovery.h"

namespace uht::saber::combine::mirror {

// Places the detours the mirrors are drawn through: the engine's scene render,
// and the Direct3D 9 device methods the mirror pass has to see. Must run after
// Install, which initialises MinHook and hands over the main camera.
// `found` is what discovery found: SINGLETON_OBJECT<DRIVE_LOGIC>'s slot, whose
// +0x10 is the player's truck, the truck's layout, and combine::CAMERA's.
// Returns false, saying why in the log, when any of them cannot be placed.
bool InstallMirrorRenderer(const Discovery& found);

}  // namespace uht::saber::combine::mirror
