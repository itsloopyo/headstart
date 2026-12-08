// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Unity IL2CPP backend, loaded into the game by Headstart. It waits for the
// game's IL2CPP runtime, reads the game's profile and hooks the frame and the
// camera renders through the runtime's own metadata. No managed code is loaded.

#include <Windows.h>

#include <chrono>
#include <exception>
#include <stdexcept>
#include <string>
#include <thread>

#include <cameraunlock/logging/file_log.h>

#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

#include "backend.h"
#include "config.h"
#include "il2cpp_api.h"
#include "paths.h"
#include "profile.h"
#include "profile_shared.h"

namespace {

namespace log = cameraunlock::logging;

HMODULE g_self = nullptr;

std::wstring ModulePath(HMODULE module) {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring FileName(const std::wstring& path) { return path.substr(path.find_last_of(L"\\/") + 1); }

std::wstring Directory(const std::wstring& path) { return path.substr(0, path.find_last_of(L"\\/")); }

constexpr auto kRuntimePoll = std::chrono::milliseconds(100);

// The domain once the game has loaded its assemblies into it.
uht::il2cpp::Domain* WaitForRuntime(const uht::il2cpp::Api& api) {
    bool said = false;
    for (;;) {
        uht::il2cpp::Domain* domain = api.domain_get();
        std::size_t assemblies = 0;
        if (domain) api.domain_get_assemblies(domain, &assemblies);
        if (assemblies > 0) return domain;
        if (!said) {
            log::Line("discovery: waiting for the IL2CPP runtime");
            said = true;
        }
        std::this_thread::sleep_for(kRuntimePoll);
    }
}

// What the profile sets for a player who has not set it in the config.
uht::GameDefaults DefaultsOf(const uht::unity::profile::Profile& profile) {
    uht::GameDefaults defaults;
    defaults.toggleKey = profile.hotkeys.toggle;
    defaults.cycleTrackingModeKey = profile.hotkeys.cycleTrackingMode;
    defaults.yawModeKey = profile.hotkeys.yawMode;
    defaults.firstPerson = profile.firstPerson.has_value();
    defaults.firstPersonKey = profile.hotkeys.firstPerson;
    defaults.lightMultiplier = profile.lightMultiplier;
    defaults.limitX = profile.limits.x;
    defaults.limitY = profile.limits.up;
    defaults.limitYDown = profile.limits.down;
    defaults.limitZ = profile.limits.forward;
    defaults.limitZBack = profile.limits.back;
    defaults.widescreen = profile.widescreen.has_value();
    for (const uht::unity::profile::Gate& g : profile.gates) defaults.cutscenes = defaults.cutscenes || g.cutscene;
    if (!defaults.cutscenes) defaults.cutscenesOff = uht::profile::NoCutsceneGate(profile.gates);
    return defaults;
}

void Run() {
    const std::wstring dir = Directory(ModulePath(g_self));
    log::Line("backend: Unity IL2CPP, %s", uht::profile::Narrow(ModulePath(nullptr)).c_str());
    const HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
    if (!gameAssembly) throw std::runtime_error("GameAssembly.dll is not loaded, so this is no IL2CPP game");
    const uht::il2cpp::Api& api = uht::il2cpp::Load(gameAssembly);
    uht::il2cpp::Thread* thread = api.thread_attach(WaitForRuntime(api));
    uht::il2cpp::CheckObjects();

    uht::unity::profile::Profile profile = uht::unity::profile::Load(dir + L"\\profiles", FileName(ModulePath(nullptr)));
    log::Line("profile: %s%s%s", profile.source.c_str(), profile.name.empty() ? "" : ", ", profile.name.c_str());
    const uht::Config config = uht::config::Load(dir, DefaultsOf(profile));
    uht::unity::Start(config, std::move(profile));
#ifdef UHT_DEV_INPUT
    // After Start, so a dev build starts its hooks exactly as a release one does.
    uht::dev::StartIsolatedInputIfAsked(dir);
#endif
    api.thread_detach(thread);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

DWORD WINAPI Main(LPVOID) {
    if (!uht::paths::OpenGameLog(g_self)) return 0;
    try {
        Run();
    } catch (const std::exception& e) {
        log::Line("FATAL: %s", e.what());
    }
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
