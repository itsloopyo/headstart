// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>

// Some natives act only for a running script (the ones that hold a camera mode
// for this frame among them). A native the game's own scripts call several
// times a frame is detoured, and the work handed here runs inside it, on that script's thread,
// after each of its calls.
namespace uht::rage::script {

// Detours `handler`; `work` runs after each of the game's calls returns. A call
// `work` makes through this same handler runs as the game's alone.
void Install(std::uintptr_t handler, std::function<void()> work);

}  // namespace uht::rage::script
