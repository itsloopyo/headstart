// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>

namespace uht::idt {

// Hooks the function at `at` with `detour` and enables it. The trampoline is
// stored in `original` before the hook is enabled, so the detour never runs
// without it. Throws naming `what` when either step fails.
template <class Fn>
void HookFunction(std::uintptr_t at, void* detour, std::atomic<Fn>& original, const char* what) {
    void* target = reinterpret_cast<void*>(at);
    Fn trampoline = nullptr;
    cameraunlock::hooks::CreateHookOrThrow(target, detour, &trampoline, what);
    original.store(trampoline, std::memory_order_release);
    cameraunlock::hooks::EnableHookOrThrow(target, what);
}

}  // namespace uht::idt
