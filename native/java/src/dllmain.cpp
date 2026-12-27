// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Java backend's native half: loaded into a JVM game by Headstart, it attaches
// to the running VM, loads the host jar from host\ beside itself and patches
// the game's classes. The pose itself is computed here, by the shared pipeline.

#include <Windows.h>

#include <exception>
#include <filesystem>
#include <latch>

#include <cameraunlock/logging/file_log.h>

#include "backend.h"
#include "jvm_path.h"
#include "module_path.h"
#include "paths.h"
#include "profile_shared.h"

namespace {

namespace log = cameraunlock::logging;
namespace fs = std::filesystem;

HMODULE g_self = nullptr;
// Counted down once the log is open, or has been refused.
std::latch g_logTried(1);

DWORD WINAPI Main(LPVOID) {
    const bool logs = uht::paths::OpenGameLog(g_self);
    g_logTried.count_down();
    if (!logs) return 0;
    try {
        const fs::path dir = fs::path(uht::java::ForJvm(uht::java::ModulePath(g_self, "the backend DLL"))).parent_path();
        log::Line("backend: Java, %s", uht::profile::Narrow(uht::java::ModulePath(nullptr, "the game's exe")).c_str());
        uht::java::RunBackend(dir);
    } catch (const std::exception& e) {
        log::Line("FATAL: %s", e.what());
    }
    return 0;
}

}  // namespace

void uht::java::AwaitLog() { g_logTried.wait(); }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
