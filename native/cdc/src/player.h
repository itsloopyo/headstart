// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/memory/safe_memory.h>

#include "discover.h"

namespace uht::cdc {

// The player entity as the camera manager's update fetches it (the getter's
// two reads, then the member), or null while there is none (a menu, a load).
// Read guarded: the context is null before a level is up and may be stale for
// a moment after one is torn down.
inline void* Entity(const found::Player& p) {
    std::uintptr_t context = 0, index = 0, record = 0, entity = 0;
    if (!cameraunlock::memory::SafeCopy(&context, p.context, 4) || !context) return nullptr;
    if (!cameraunlock::memory::SafeCopy(&index, context + p.slot, 4) || !cameraunlock::memory::SafeCopy(&record, context + index * 4, 4) || !record) return nullptr;
    if (!cameraunlock::memory::SafeCopy(&entity, record + p.member, 4)) return nullptr;
    return reinterpret_cast<void*>(entity);
}

}  // namespace uht::cdc
