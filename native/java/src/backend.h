// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <filesystem>

namespace uht::java {

// Attaches to the process's Java VM, picks the profile by the main class,
// loads the host from `dir`\host and patches the game. Throws, with the game
// left as it was, when anything the profile names is not there.
void RunBackend(const std::filesystem::path& dir);

// Until the game's log is open, or could not be opened. Not to be called under the loader lock.
void AwaitLog();

}  // namespace uht::java
