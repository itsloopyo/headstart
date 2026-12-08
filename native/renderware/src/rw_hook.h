// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

namespace uht::rw {

// Hooks the function a capture names, starting MinHook first when nothing has.
// `original` gets the trampoline to the game's own before the hook is enabled,
// since a game thread can enter the detour, which jumps through it, at once.
// Throws when the hook cannot go in.
void HookFunction(const std::string& name, void* detour, void*& original);

}  // namespace uht::rw
