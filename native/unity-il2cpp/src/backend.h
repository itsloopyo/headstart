// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "config.h"
#include "profile.h"

namespace uht::unity {

// Hooks the frame and the camera renders of the IL2CPP game this DLL is in and
// draws the head pose from then on. Call once, from a thread attached to the
// IL2CPP domain, with the log open.
void Start(const Config& config, profile::Profile profile);

}  // namespace uht::unity
