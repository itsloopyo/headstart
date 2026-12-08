// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Minimal assertion helpers shared by the test binaries. No framework: these
// tests are linked into tiny standalone executables that ctest runs, and a
// pass/fail line per check is all the output a CI log needs.

#include <cstdio>

namespace bb_test {

inline int g_checks = 0;
inline int g_failures = 0;

// Returns what it checked, so a test that cannot meaningfully continue past a
// failed precondition can bail out instead of cascading. Most call sites ignore
// it.
inline bool Check(bool cond, const char* what) {
    ++g_checks;
    if (cond) {
        std::printf("  ok:   %s\n", what);
        return true;
    }
    std::printf("  FAIL: %s\n", what);
    ++g_failures;
    return false;
}


inline int Summary(const char* suite) {
    std::printf("\n%s: %d checks, %d failed\n", suite, g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

}  // namespace bb_test
