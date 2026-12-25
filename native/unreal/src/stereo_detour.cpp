// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_detour.h"

#include <format>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>

#include "runtime_hooks.h"

namespace uht::eyes {

namespace hooks = ::cameraunlock::hooks;

std::uintptr_t DetourInPlace(std::uintptr_t function, void* detour, std::uintptr_t round, const char* name) {
    if (round) return round;
    const std::lock_guard<std::mutex> hold(RuntimeHooks());
    hooks::InitializeHooksOrThrow();
    void* past = nullptr;
    const hooks::HookStatus s = hooks::HookManager::Instance().CreateHook(reinterpret_cast<void*>(function), detour, &past);
    if (s != hooks::HookStatus::Ok) throw std::runtime_error(std::format("no detour on {}: {}", name, hooks::HookStatusToString(s)));
    return reinterpret_cast<std::uintptr_t>(past);
}

std::string SwitchInPlace(std::uintptr_t function, bool on, const char* name) {
    const std::lock_guard<std::mutex> hold(RuntimeHooks());
    auto& manager = hooks::HookManager::Instance();
    const hooks::HookStatus s = on ? manager.EnableHook(reinterpret_cast<void*>(function)) : manager.DisableHook(reinterpret_cast<void*>(function));
    if (s == hooks::HookStatus::Ok) return {};
    return std::format("the detour on {} was not switched {}: {}", name, on ? "on" : "off", hooks::HookStatusToString(s));
}

}  // namespace uht::eyes
