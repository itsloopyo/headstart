// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <exception>

#ifdef _WIN32
#include <cameraunlock/hooks/hook_manager.h>
#endif
#include <cameraunlock/logging/file_log.h>

namespace uht {

// Logs a backend's start-up throw as FATAL and disables every MinHook detour it made. A
// throw part way through leaves the hooks that went in before it live, posing the view
// with no toggle key registered. Call sites, pointers and breakpoints a backend rewrote by
// hand are not MinHook's, and are not undone here. A Linux build hooks nothing.
inline void BackendFatal(const std::exception& e) {
    namespace log = cameraunlock::logging;
    log::Line("FATAL: %s", e.what());
#ifdef _WIN32
    namespace hooks = cameraunlock::hooks;
    hooks::HookManager& manager = hooks::HookManager::Instance();
    if (!manager.IsInitialized()) return;
    if (const hooks::HookStatus s = manager.DisableAllHooks(); s == hooks::HookStatus::Ok)
        log::Line("backend: every MinHook detour it had put in is disabled");
    else
        log::Line("backend: the MinHook detours it had put in could not all be disabled: %s", hooks::HookStatusToString(s));
#endif
}

}  // namespace uht
