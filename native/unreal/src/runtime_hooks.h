// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <mutex>

namespace uht {

// Held by whatever makes or takes out a hook once the game runs. MinHook keeps
// its own lock, but HookManager's list of hooks has none, and hooks are made
// after attach on more than one thread.
inline std::mutex& RuntimeHooks() {
    static std::mutex m;
    return m;
}

}  // namespace uht
