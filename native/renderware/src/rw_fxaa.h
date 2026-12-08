// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "rw_profile.h"

// [fxaa] (rw_profile.h Fxaa): an FXAA pass over the game's 3D, drawn as the
// game calls the profile's `before` function, before its HUD. Fxaa turns it on
// and off as the settings file changes.
namespace uht::rw::fxaa {

// Compiles the shaders. The first time Fxaa is on, now or after an edit, a
// thread of its own waits for the game's device and hooks `before` and the
// device's Reset. Logs `feature: fxaa` as the setting and the hook stand.
// Call it last: it hooks from that thread.
void Start(const profile::Profile& p, bool on);

}  // namespace uht::rw::fxaa
