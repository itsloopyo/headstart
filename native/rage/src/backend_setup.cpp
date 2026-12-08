// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "backend_setup.h"

#include <Windows.h>

#include <Psapi.h>

#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "pose_applier.h"

namespace uht::rage::setup {

namespace log = cameraunlock::logging;

std::wstring ExeName() {
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    return exe.substr(exe.find_last_of(L"\\/") + 1);
}

Image MainImage() {
    MODULEINFO mi{};
    if (!GetModuleInformation(GetCurrentProcess(), GetModuleHandleW(nullptr), &mi, sizeof(mi)))
        throw std::runtime_error("GetModuleInformation failed for the game's image");
    const Image image{reinterpret_cast<std::uintptr_t>(mi.lpBaseOfDll), mi.SizeOfImage};
    log::Line("module: base 0x%llx, size 0x%lx", static_cast<unsigned long long>(image.base), mi.SizeOfImage);
    return image;
}

void StartHooks() {
    cameraunlock::hooks::InitializeHooksOrThrow();
}

void SetYaw(bool configWorldSpaceYaw, const std::optional<bool>& profilePin) {
    uht::view::SetWorldSpaceYaw(configWorldSpaceYaw);
    if (profilePin) {
        uht::view::PinWorldSpaceYaw(*profilePin);
        log::Line("yaw: %s for this game (its profile)", *profilePin ? "world" : "camera-local");
    }
}

}  // namespace uht::rage::setup
