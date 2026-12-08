// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "memscan.h"

#include <Windows.h>

#include <cameraunlock/memory/safe_memory.h>

namespace uht::evolution::memscan {

bool Readable(std::uintptr_t a) {
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery(reinterpret_cast<void*>(a), &m, sizeof(m))) return false;
    return m.State == MEM_COMMIT && (m.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS));
}

bool Read(std::uintptr_t a, std::uint32_t& out) {
    return a % 4 == 0 && Readable(a) && cameraunlock::memory::SafeRead(a, out);
}

bool ReadByte(std::uintptr_t a, std::uint8_t& out) {
    return Readable(a) && cameraunlock::memory::SafeRead(a, out);
}

}  // namespace uht::evolution::memscan
