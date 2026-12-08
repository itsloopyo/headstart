// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/vtable_slot.h>

#include "image.h"

namespace uht::mtf {

// Hooks the game's function at `fn` with `detour` and turns the hook on;
// `original` gets the way to call the game's own. Throws naming `what` when
// either step fails.
inline void Hook(const image::Image& img, std::uintptr_t fn, void* detour, void** original, const std::string& what) {
    const std::string named = what + " at " + img.Name(fn);
    cameraunlock::hooks::CreateHookOrThrow(fn, detour, original, named.c_str());
    cameraunlock::hooks::EnableHookOrThrow(fn, named.c_str());
}

// The vtable entries core's HookOrPointVtables pointed at a detour where
// MinHook found no memory near the game's function for its trampoline
// (Monster Hunter: World reserves the space around its image before the
// backend is in, seen 2026-11-11), for an install that fails to put back.
inline ::cameraunlock::hooks::SlotSwaps g_pointedVtables;

}  // namespace uht::mtf
