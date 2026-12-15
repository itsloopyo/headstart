// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <iterator>
#include <string>
#include <vector>

// The shipped profiles of Unreal Engine 3 games; every other profile in the
// folder is a UE4 or UE5 game's. Each with the builds its game ships, the
// 64-bit backend's, the 32-bit one's or both, and whether its paths may call.
// That is false for the two games recorded as having no ProcessEvent found;
// for the rest it is true, which a profile with a [[follow]], a [head] or a
// call in a path needs to pass ue3::CheckProfile at all.
namespace uht::test {

struct Ue3Profile {
    const char* file;
    bool x64, x86;
    bool canCall;
};

inline constexpr Ue3Profile kUe3Profiles[] = {
    {"ACM.toml", false, true, true},
    {"BEGame.toml", true, false, true},
    {"BioShockInfinite.toml", false, true, false},
    {"Dishonored.toml", true, true, false},
    {"DunDefGame.toml", true, true, true},
    {"MirrorsEdge.toml", false, true, true},
    {"OLGame.toml", true, false, true},
    {"SpecOpsTheLine.toml", false, true, true},
};

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "ue3_profiles.prerelease.inc"
#endif

// Both lists, this repository's games and headstart-prerelease's where it is.
inline std::vector<Ue3Profile> Ue3Profiles() {
    std::vector<Ue3Profile> out(std::begin(kUe3Profiles), std::end(kUe3Profiles));
#ifdef UHT_PRERELEASE_PROFILES_DIR
    out.insert(out.end(), std::begin(kPrereleaseUe3Profiles), std::end(kPrereleaseUe3Profiles));
#endif
    return out;
}

inline const Ue3Profile* Ue3ProfileNamed(const std::string& file) {
    for (const Ue3Profile& p : kUe3Profiles)
        if (file == p.file) return &p;
#ifdef UHT_PRERELEASE_PROFILES_DIR
    for (const Ue3Profile& p : kPrereleaseUe3Profiles)
        if (file == p.file) return &p;
#endif
    return nullptr;
}

}  // namespace uht::test
