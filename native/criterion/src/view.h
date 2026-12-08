// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "profile.h"
#include "trackers.h"

// The head pose on the camera transforms the main view is drawn with (the
// menus' projection, the city's packed per-object transforms; projection.h)
// and on the profile's [[camera_constant]]s, held off by its [gates] (gates.h).
namespace uht::criterion::view {

// Hooks Direct3D 9's Present and SetVertexShaderConstantF, read from a probe
// device's table, and for a profile with [[camera_constant]]s the shader,
// pixel constant, Reset and draw methods. Throws when a hook does not go in.
void Install(uht::view::Trackers& trackers, const profile::Profile& profile);

}  // namespace uht::criterion::view
