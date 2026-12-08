// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_hook.h"

#include <cstdint>

#include <cameraunlock/hooks/hook_manager.h>

#include "rw_live.h"

namespace uht::rw {

void HookFunction(const std::string& name, void* detour, void*& original) {
    cameraunlock::hooks::InstallHookOrThrow(live::FunctionAddress(name), detour, &original, name.c_str());
}

}  // namespace uht::rw
