// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

namespace uht::bugbear {

struct MadeHook {
    void* target;
    const char* what;
};
inline std::vector<MadeHook> g_madeHooks;

// Makes the detour of the function at `target` to `detour`, off until
// EnableHooks; `original` gets the trampoline. Throws naming `what` when it
// cannot.
template <typename Fn>
void Hook(std::uintptr_t target, Fn detour, Fn* original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(target, detour, original, what);
    g_madeHooks.push_back({reinterpret_cast<void*>(target), what});
}

// Turns on every hook Hook made, in the order they were made. Throws naming
// the one that fails, with those already on turned off again.
inline void EnableHooks() {
    using cameraunlock::hooks::HookStatus;
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    for (const MadeHook& h : g_madeHooks)
        if (const HookStatus s = hooks.EnableHook(h.target); s != HookStatus::Ok) {
            const HookStatus off = hooks.DisableAllHooks();
            throw std::runtime_error(std::string("enabling the hook on ") + h.what + ": " + cameraunlock::hooks::HookStatusToString(s) +
                                     (off == HookStatus::Ok ? "" : std::string("; the hooks already on could not be turned off: ") +
                                                                       cameraunlock::hooks::HookStatusToString(off)));
        }
}

}  // namespace uht::bugbear
