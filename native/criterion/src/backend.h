// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

namespace uht::criterion {

// Reads the profile and settings and installs the render hooks. Runs on
// the thread DllMain starts; returns once they are in, or throws.
void RunBackend(HMODULE self);

}  // namespace uht::criterion
