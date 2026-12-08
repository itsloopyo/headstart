// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The DLL entry of every backend that only opens the game's log and runs. A backend's
// CMakeLists adds it with uht_backend_entry(), which names the namespace holding the
// backend's RunBackend and the DLL's name for the debugger.

#include <Windows.h>

#include <exception>
#include <string>

#include "backend_fatal.h"
#include "paths.h"

namespace UHT_BACKEND_NAMESPACE {

// Finds what the backend needs in the game and installs its hooks. Runs on the thread
// DllMain starts; returns once the hooks are in, or throws.
void RunBackend(HMODULE self);

}  // namespace UHT_BACKEND_NAMESPACE

namespace {

HMODULE g_self = nullptr;

DWORD WINAPI Main(LPVOID) {
    if (!uht::paths::OpenGameLog(g_self)) return 0;
    try {
        UHT_BACKEND_NAMESPACE::RunBackend(g_self);
    } catch (const std::exception& e) {
        uht::BackendFatal(e);
    }
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        // Discovery reads the game's memory and code and installs hooks; none of that may
        // run under the loader lock.
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr)) {
            CloseHandle(thread);
        } else {
            // The log is opened by that thread, so the debugger's output is all there is to say it in.
            const std::string line = UHT_BACKEND_NAME ": no thread to start the backend on, error " + std::to_string(GetLastError()) + "\n";
            OutputDebugStringA(line.c_str());
        }
    }
    return TRUE;
}
