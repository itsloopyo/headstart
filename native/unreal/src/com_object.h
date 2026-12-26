// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Whether an address found in an engine's memory is a COM object that can be called.

#pragma once

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include <cameraunlock/memory/memory_view.h>

namespace uht::com {

inline bool Executable(std::uintptr_t at) {
    MEMORY_BASIC_INFORMATION info{};
    constexpr DWORD kExecutes = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return VirtualQuery(reinterpret_cast<const void*>(at), &info, sizeof info) && info.State == MEM_COMMIT && info.Protect & kExecutes;
}

// `p` holds a table of functions in one of `modules`. The start of the table is checked too: modules have data of their own whose first
// value points into the module, and calling through that ends the game. The functions may be another module's, as overlays replace them.
template <std::size_t N>
bool IsObjectOf(const cameraunlock::memory::Memory& mem, std::uintptr_t p, const wchar_t* const (&modules)[N]) {
    if (!cameraunlock::memory::PlausiblePtr(p)) return false;
    const std::uintptr_t table = mem.Ptr(p);
    MEMORY_BASIC_INFORMATION info{};
    if (!table || !VirtualQuery(reinterpret_cast<const void*>(table), &info, sizeof info) || !info.AllocationBase) return false;
    if (std::ranges::none_of(modules, [&](const wchar_t* m) { return info.AllocationBase == static_cast<void*>(GetModuleHandleW(m)); })) return false;
    for (std::size_t slot = 0; slot < 3; ++slot)  // QueryInterface, AddRef and Release
        if (!Executable(mem.Ptr(table + slot * sizeof(void*)))) return false;
    return true;
}

}  // namespace uht::com
