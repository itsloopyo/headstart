// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <string>

#include "profile_shared.h"

// A Thekla engine game's profile. The backend finds the camera, the engine's
// ray and the HUD's reticle and cursor in the game's code (discover.h), so a
// profile names nothing by path: it gives the game's defaults, the lean's
// standoff and what the game does not have.
namespace uht::thekla::profile {

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    // [absent] <feature> = "<what the game does not have>", by feature
    // (kAbsent in profile.cpp).
    std::map<std::string, std::string> absent;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::thekla::profile
