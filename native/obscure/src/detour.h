// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/vtable_slot.h>

// Putting the backend's code in front of the game's. The backend thread only:
// a hook made on the render thread goes through post::HookFromRenderThread.
namespace uht::obscure::detour {

// The entry at `offset` of each of `vtables` pointed at `fn`; `kind` names the
// classes in errors ("gun", "flashlight").
inline void PatchVtables(const std::vector<std::uintptr_t>& vtables, std::uintptr_t offset, void* fn, const char* kind) {
    for (const std::uintptr_t vtable : vtables)
        ::cameraunlock::hooks::SwapSlot(reinterpret_cast<void**>(vtable + offset), fn, std::string("a ") + kind + " class's entry");
}

}  // namespace uht::obscure::detour
