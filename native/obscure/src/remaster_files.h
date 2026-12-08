// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

// Loose files that take the place of the ones in the game's .hvp packs, for
// higher-resolution art. The game's file open looks in its packs first and
// only reads from disk when a pack has no such file, so a file of the same
// name beside the exe changes nothing; this sends the open to the override
// folder first.
namespace uht::obscure::remaster::files {

// Where a game path lands under the override folder: separators made '\',
// a leading "./" dropped. Nothing for a path that could leave the folder
// (absolute, a drive, or a ".." part).
inline std::optional<std::string> UnderFolder(const std::string& gamePath) {
    std::string p = gamePath;
    for (char& c : p)
        if (c == '/') c = '\\';
    while (p.rfind(".\\", 0) == 0) p.erase(0, 2);
    if (p.empty() || p[0] == '\\' || p.find(':') != std::string::npos) return std::nullopt;
    std::size_t start = 0;
    for (;;) {
        const std::size_t end = p.find('\\', start);
        if (p.compare(start, (end == std::string::npos ? p.size() : end) - start, "..") == 0) return std::nullopt;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return p;
}

// Hooks the game's file open; `folder` is the override folder, absolute and in the ANSI code
// page the game opens files by.
void Install(const std::string& folder);

}  // namespace uht::obscure::remaster::files
