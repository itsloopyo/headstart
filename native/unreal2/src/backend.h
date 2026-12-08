// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

namespace uht::ue2 {

// Waits for the engine, measures its objects, finds ProcessEvent and installs
// the view hook. Runs on the thread DllMain starts and returns once the hook
// is in, or throws.
void RunBackend(HMODULE self);

}  // namespace uht::ue2
