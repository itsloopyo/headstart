// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <stdexcept>
#include <string>

namespace uht::java {

// The full path of `module` (null for the process's exe); `name` says which in the error.
inline std::wstring ModulePath(HMODULE module, const char* name) {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0)
            throw std::runtime_error(std::string("GetModuleFileNameW failed for ") + name + " (error " + std::to_string(GetLastError()) + ")");
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

}  // namespace uht::java
