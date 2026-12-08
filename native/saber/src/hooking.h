// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>

namespace uht::saber {

// Creates a detour, enabled, and throws naming `what` when it cannot. The
// caller releases `hook` once every detour it needs is in, so a later failure
// takes the earlier ones out with it.
inline void CreateHook(cameraunlock::hooks::ScopedHook& hook, void* target, void* detour, void** original, const char* what) {
    using cameraunlock::hooks::HookStatus;
    const HookStatus status = hook.Create(target, detour, original);
    if (status != HookStatus::Ok)
        throw std::runtime_error(std::string("hooking ") + what + " failed: " + cameraunlock::hooks::HookStatusToString(status));
}

}  // namespace uht::saber
