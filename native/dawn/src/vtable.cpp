// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vtable.h"

#include <string>

#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::dawn::vtable {

namespace log = ::cameraunlock::logging;

void Patch(std::uintptr_t moduleBase, std::uint32_t vtable, int slot, SlotFn with, SlotFn& original, const char* what) {
    auto** at = reinterpret_cast<void**>(moduleBase + vtable + static_cast<std::uintptr_t>(slot) * 8);
    // The game's threads call the slot from the moment it is written, and the
    // hook calls on through `original`.
    original = reinterpret_cast<SlotFn>(*at);
    ::cameraunlock::hooks::SwapSlot(at, reinterpret_cast<void*>(with), what);
    log::Line("view: %s (slot %d, %p) now runs through the backend", what, slot, reinterpret_cast<void*>(original));
}

}  // namespace uht::dawn::vtable
