// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>

// What the Creation detours share: putting one in, rate-limiting what they
// log, and writing into the game's memory from inside one.
namespace uht::creation {

// Detours the function at `at` to `detour`, its original in `*original`.
// Throws, with no detour left behind, when it does not go in.
template <typename Fn>
void Hook(std::uintptr_t at, void* detour, Fn* original, const char* what) {
    namespace hooks = cameraunlock::hooks;
    auto& hm = hooks::HookManager::Instance();
    hooks::CreateHookOrThrow(at, detour, original, what);
    if (const auto s = hm.EnableHook(reinterpret_cast<void*>(at)); s != hooks::HookStatus::Ok) {
        hm.RemoveHook(reinterpret_cast<void*>(at));
        throw std::runtime_error(std::string("detour on ") + what + " not enabled: " + hooks::HookStatusToString(s));
    }
}

// How often a tally of the last stretch is logged, and a line that repeats while its cause lasts:
// often enough for a dev build's test to read, once a minute in release.
#ifdef UHT_DEV_INPUT
inline constexpr ULONGLONG kTallyLogMs = 10000;
inline constexpr ULONGLONG kRepeatLogMs = 1000;
#else
inline constexpr ULONGLONG kTallyLogMs = 60000;
inline constexpr ULONGLONG kRepeatLogMs = 60000;
#endif

// True for one caller once `everyMs` have passed since `last`, which it moves on.
inline bool Due(std::atomic<ULONGLONG>& last, ULONGLONG everyMs) {
    const ULONGLONG now = GetTickCount64();
    ULONGLONG before = last.load();
    return now - before >= everyMs && last.compare_exchange_strong(before, now);
}

}  // namespace uht::creation
