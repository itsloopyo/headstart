// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once
#include <windows.h>
#include <cstdint>

namespace uht::saber {

// Whether a committed page with protection `protect` can be read without a fault.
inline bool ReadableProtection(DWORD protect) {
    if (protect & PAGE_GUARD) return false;
    const DWORD access = protect & 0xff;
    return access == PAGE_READONLY || access == PAGE_READWRITE || access == PAGE_WRITECOPY || access == PAGE_EXECUTE_READ ||
           access == PAGE_EXECUTE_READWRITE || access == PAGE_EXECUTE_WRITECOPY;
}

template<class T> bool ReadGameValue(std::uintptr_t address, T& value) {
    if (address % alignof(T) != 0) return false;
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value, sizeof(value), &copied) && copied == sizeof(value);
}

}  // namespace uht::saber
