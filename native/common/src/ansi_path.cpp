// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ansi_path.h"

#include <Windows.h>

#include <stdexcept>

#include "profile_shared.h"

namespace uht::ansi {

std::optional<std::string> Spell(const std::wstring& w) {
    // With Windows' "Use Unicode UTF-8" setting the ANSI code page is UTF-8, which spells
    // everything and takes neither WC_NO_BEST_FIT_CHARS nor a used-default flag.
    if (GetACP() == CP_UTF8) {
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return std::nullopt;
        std::string out(static_cast<std::size_t>(n), '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr) != n) return std::nullopt;
        return out;
    }
    BOOL lost = FALSE;
    const int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, &lost);
    if (n <= 0 || lost) return std::nullopt;
    std::string out(static_cast<std::size_t>(n), '\0');
    if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, &lost) != n) return std::nullopt;
    if (lost) return std::nullopt;
    return out;
}

std::string Path(const std::wstring& path) {
    if (auto ansi = Spell(path)) return *ansi;
    const DWORD n = GetShortPathNameW(path.c_str(), nullptr, 0);
    std::wstring shortPath(n, L'\0');
    if (n != 0) shortPath.resize(GetShortPathNameW(path.c_str(), shortPath.data(), n));
    if (n == 0 || shortPath.empty())
        throw std::runtime_error(uht::profile::Narrow(path) + " cannot be spelt in this PC's ANSI code page, and its short name could not be read (error " +
                                 std::to_string(GetLastError()) + ")");
    if (auto ansi = Spell(shortPath)) return *ansi;
    throw std::runtime_error(uht::profile::Narrow(path) + " cannot be spelt in this PC's ANSI code page, and has no short name that can (short names may be off on its drive)");
}

}  // namespace uht::ansi
