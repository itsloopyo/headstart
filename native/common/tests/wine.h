// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdio>

#include "check.h"

namespace uht::test {

// Wine's ntdll exports wine_get_version; Windows' does not.
inline bool UnderWine() {
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return wine;
}

// For a check that holds on Windows only: under Wine, counts the skip, says why, and is true.
inline bool SkippedUnderWine(const char* reason) {
    if (!UnderWine()) return false;
    ++g_skips;
    std::printf("skipped under Wine: %s\n", reason);
    return true;
}

}  // namespace uht::test
