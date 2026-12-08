// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

// The game's loader puts its code in place at run time and leaves some pages of
// the image unreadable, so the image is only ever read range by range, as
// Windows says each range is.
namespace uht::rage {

inline std::int32_t Rel32(const std::uint8_t* p) {
    std::int32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline std::uint32_t U32(const std::uint8_t* p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

// Every committed, readable range of [base, base + size), read in place.
template <class F>
void ForEachReadable(std::uintptr_t base, std::size_t size, F&& f) {
    std::uintptr_t at = base;
    while (at < base + size) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof(mbi))) break;
        const auto start = std::max(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress), at);
        const std::uintptr_t end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        const DWORD prot = mbi.Protect & 0xFF;
        const bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) &&
                              (prot == PAGE_READONLY || prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READ ||
                               prot == PAGE_EXECUTE_READWRITE || prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_WRITECOPY);
        if (readable) f(reinterpret_cast<const std::uint8_t*>(start), std::min(end, base + size) - start);
        at = end;
    }
}

}  // namespace uht::rage
