// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>

// A hand-written runner: every check counts, a failure prints and the run goes
// on, and main prints one tally last and exits non-zero on any failure.
namespace uht::test {

inline int g_checks = 0;
inline int g_failures = 0;
// Parts of a test left out under Wine (wine.h's SkippedUnderWine), each said with its reason as it is
// skipped. A part may hold several checks.
inline int g_skips = 0;

inline bool Near(double a, double b, double tolerance = 1e-6) { return std::fabs(a - b) < tolerance; }

inline bool Throws(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

// A test that throws counts as one failure, and the run goes on to the next.
inline void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

inline int Tally() {
    if (g_skips)
        std::printf("%d checks, %d failed, %d parts skipped under Wine\n", g_checks, g_failures, g_skips);
    else
        std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

// An exception that escapes a test would otherwise end the run through abort
// with no output at all: print what it said and the tally so far first. MSVC
// keeps the handler per thread, so this covers the thread main runs on only.
inline const bool g_reports_uncaught = [] {
    std::set_terminate([] {
        if (const std::exception_ptr e = std::current_exception()) {
            try {
                std::rethrow_exception(e);
            } catch (const std::exception& x) {
                std::printf("FAIL uncaught exception: %s\n", x.what());
            } catch (...) {
                std::printf("FAIL uncaught exception that is not a std::exception\n");
            }
        } else {
            std::printf("FAIL std::terminate called with no exception\n");
        }
        std::printf("%d checks, %d failed, then the run stopped\n", g_checks, g_failures);
        std::fflush(stdout);
        std::abort();
    });
    return true;
}();

}  // namespace uht::test

#define CHECK(cond)                                                     \
    do {                                                                \
        ++::uht::test::g_checks;                                        \
        if (!(cond)) {                                                  \
            ++::uht::test::g_failures;                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)
