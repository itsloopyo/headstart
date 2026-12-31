// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <exception>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "backend.h"
#include "backend_fatal.h"
#include "paths.h"
#include "wine_host.h"

namespace {

namespace log = cameraunlock::logging;

HMODULE g_self = nullptr;

// Thief: Deadly Shadows starts a mission by running its executable again, and
// the first copy can stay up holding its log; the new copy then logs to a name
// with its process id in it, which Headstart looks for first (headstart-core
// backend::log_path). Returns false when the backend must not run, having
// logged why in the central log.
bool OpenLog() {
    uht::paths::Place place;
    std::wstring stem;
    std::optional<unsigned long> pid;
    try {
        place = uht::paths::ForModule(g_self);
        stem = uht::paths::ExeStem();
        pid = uht::wine_host::FilePid();
    } catch (const std::exception& e) {
        uht::paths::OpenCentralLogFatal(e.what());
        return false;
    }
    const std::wstring shared = place.Log(stem, L"");
    const std::wstring own = place.Log(stem, L"." + std::to_wstring(pid.value_or(GetCurrentProcessId())));
    log::Open(shared);
    if (log::IsOpen()) {
        log::Line("%s", place.Describe().c_str());
        // A log of this process id left by an earlier run would be read as this one's.
        if (!DeleteFileW(own.c_str())) {
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND)
                log::Line("log: %ls, left by an earlier process with this id, could not be deleted (error %lu), and HeadStart will read it for this one",
                          own.c_str(), error);
        }
        return true;
    }
    log::Open(own);
    if (!log::IsOpen()) {
        uht::paths::DebugFatal("neither the log " + uht::paths::Utf8(shared) + " nor " + uht::paths::Utf8(own) + " could be opened (" +
                               place.Describe() + "); the backend does not run");
        return false;
    }
    log::Line("%s", place.Describe().c_str());
    log::Line("log: %ls is held by another process (the game's first copy, still running), so this one logs here", shared.c_str());
    return true;
}

DWORD WINAPI Main(LPVOID) {
    if (!OpenLog()) return 0;
    try {
        uht::ue2::RunBackend(g_self);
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
        // Discovery waits for the engine to start and reads its objects; none
        // of that may run under the loader lock.
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(thread);
        else
            uht::paths::DebugFatal("no thread to start the backend on, error " + std::to_string(GetLastError()));
    }
    return TRUE;
}
