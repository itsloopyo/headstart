// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_modules.h"

#include <psapi.h>

#include <algorithm>
#include <stdexcept>

namespace uht::idtech {
namespace {

std::wstring PathOf(HMODULE m) {
    std::wstring p(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(m, p.data(), static_cast<DWORD>(p.size()));
        if (n == 0) throw std::runtime_error("GetModuleFileNameW failed: " + std::to_string(GetLastError()));
        if (n < p.size()) return p.substr(0, n);
        p.resize(p.size() * 2);
    }
}

}  // namespace

std::vector<std::pair<HMODULE, std::wstring>> GameModules() {
    const std::wstring exe = PathOf(nullptr);
    const std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/") + 1);
    std::vector<HMODULE> mods(1024);
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods.data(), static_cast<DWORD>(mods.size() * sizeof(HMODULE)), &bytes))
        throw std::runtime_error("EnumProcessModules failed: " + std::to_string(GetLastError()));
    mods.resize(std::min<std::size_t>(mods.size(), bytes / sizeof(HMODULE)));
    std::vector<std::pair<HMODULE, std::wstring>> out;
    for (HMODULE m : mods) {
        const std::wstring p = PathOf(m);
        if (p.size() > dir.size() && _wcsnicmp(p.c_str(), dir.c_str(), dir.size()) == 0 &&
            p.find_first_of(L"\\/", dir.size()) == std::wstring::npos)
            out.emplace_back(m, p.substr(dir.size()));
    }
    return out;
}

}  // namespace uht::idtech
