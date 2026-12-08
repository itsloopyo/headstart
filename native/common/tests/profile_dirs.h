// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <filesystem>
#include <string>
#include <vector>

// The folders a backend's shipped profiles are in: this repository's, which a backend whose
// games are all pre-release does not have, then headstart-prerelease's, which a build on CI or
// with HEADSTART_NO_PRERELEASE set goes without (UHT_PRERELEASE_PROFILES_DIR,
// native/common/prerelease.cmake).
inline std::vector<std::filesystem::path> ShippedProfileDirs(const std::filesystem::path& here) {
    std::vector<std::filesystem::path> out;
    if (std::filesystem::is_directory(here)) out.push_back(here);
#ifdef UHT_PRERELEASE_PROFILES_DIR
    if (std::filesystem::is_directory(UHT_PRERELEASE_PROFILES_DIR)) out.push_back(UHT_PRERELEASE_PROFILES_DIR);
#endif
    return out;
}

// Every file in a backend's shipped profile folders, both of them.
inline std::vector<std::filesystem::directory_entry> ShippedProfiles(const std::filesystem::path& here) {
    std::vector<std::filesystem::directory_entry> out;
    for (const auto& dir : ShippedProfileDirs(here))
        for (const auto& e : std::filesystem::directory_iterator(dir)) out.push_back(e);
    return out;
}

// The shipped profile `file` of a backend, from whichever folder holds it; empty when neither
// does, which without headstart-prerelease is every one it holds.
inline std::filesystem::path FindShippedProfile(const std::filesystem::path& here, const std::string& file) {
    for (const auto& dir : ShippedProfileDirs(here))
        if (std::filesystem::exists(dir / file)) return dir / file;
    return {};
}
