// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <string>

#include "profile_shared.h"

// A Volition game's profile. The backend finds the camera and the HUD's
// reticle in the game's code (discover.h), so a profile names nothing by
// path: it gives the game's defaults and what the game does not have.
namespace uht::volition::profile {

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    // [absent] <feature> = "<what the game does not have>", by feature
    // (kAbsent in profile.cpp).
    std::map<std::string, std::string> absent;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`. Throws when none does: the backend runs only a game a profile
// names (manifest.toml needs_profile).
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::volition::profile
